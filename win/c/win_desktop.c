// C23 Win32 shim for skybleed's DesktopWin backend.
//
// Invariants:
// - Zero Blood-side callbacks: EnumDisplayMonitors / EnumWindows callbacks stay 100% in C.
// - Flat caller-owned @repr(C) structs and byte buffers only.
// - InitOnce Per-Monitor V2 DPI awareness; non-blocking focus activation; atomic UTF-16 surrogate SendInput.
// - Overflow-safe signed coordinate math and bounded dimensions (<= 32768).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "win_desktop.h"

static INIT_ONCE g_dpi_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_dpi_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    (void)SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    return TRUE;
}

static void ensure_dpi_aware(void) {
    (void)InitOnceExecuteOnce(&g_dpi_once, init_dpi_cb, NULL, NULL);
}

static uint32_t wide_to_utf8_buf(const wchar_t *src, uint8_t *dst, uint32_t cap) {
    if (!src || !dst || cap == 0u) {
        return 0u;
    }
    int src_len = (int)wcslen(src);
    if (src_len <= 0) {
        return 0u;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, src, src_len, (char *)dst, (int)cap, NULL, NULL);
    if (n > 0) {
        return (uint32_t)n;
    }
    int needed = WideCharToMultiByte(CP_UTF8, 0, src, src_len, NULL, 0, NULL, NULL);
    if (needed <= 0) {
        return 0u;
    }
    char *tmp = (char *)malloc((size_t)needed);
    if (!tmp) {
        return 0u;
    }
    int written = WideCharToMultiByte(CP_UTF8, 0, src, src_len, tmp, needed, NULL, NULL);
    if (written <= 0) {
        free(tmp);
        return 0u;
    }
    uint32_t copy = (uint32_t)written;
    if (copy > cap) {
        copy = cap;
        while (copy > 0u && (((uint8_t)tmp[copy] & 0xC0u) == 0x80u)) {
            copy--;
        }
    }
    memcpy(dst, tmp, copy);
    free(tmp);
    return copy;
}

static bool rect_dims_valid(const RECT *rc, uint32_t *out_w, uint32_t *out_h) {
    int64_t w = (int64_t)rc->right - (int64_t)rc->left;
    int64_t h = (int64_t)rc->bottom - (int64_t)rc->top;
    if (w <= 0 || h <= 0 || w > (int64_t)WIN_MAX_DIM || h > (int64_t)WIN_MAX_DIM) {
        return false;
    }
    if (out_w) *out_w = (uint32_t)w;
    if (out_h) *out_h = (uint32_t)h;
    return true;
}

static bool get_window_bounds(HWND hwnd, RECT *out_rc) {
    if (!out_rc) {
        return false;
    }
    HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, out_rc, (DWORD)sizeof(*out_rc));
    if (SUCCEEDED(hr) && rect_dims_valid(out_rc, NULL, NULL)) {
        return true;
    }
    if (GetWindowRect(hwnd, out_rc) && rect_dims_valid(out_rc, NULL, NULL)) {
        return true;
    }
    return false;
}

static bool is_window_cloaked(HWND hwnd) {
    DWORD cloaked = 0;
    HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, (DWORD)sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0;
}

// -----------------------------------------------------------------------------
// Monitor enumeration
// -----------------------------------------------------------------------------

typedef struct MonitorEnumCtx {
    WinMonitorRaw *out;
    uint32_t       cap;
    uint32_t       count;
    HMONITOR       fg_mon;
} MonitorEnumCtx;

static BOOL CALLBACK enum_monitor_cb(HMONITOR hmon, HDC hdc, LPRECT lprc, LPARAM lparam) {
    (void)hdc;
    (void)lprc;
    MonitorEnumCtx *ctx = (MonitorEnumCtx *)lparam;
    if (ctx->count >= ctx->cap) {
        return FALSE;
    }

    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hmon, (LPMONITORINFO)&mi)) {
        return TRUE;
    }

    uint32_t w = 0u, h = 0u;
    if (!rect_dims_valid(&mi.rcMonitor, &w, &h)) {
        return TRUE;
    }

    WinMonitorRaw *slot = &ctx->out[ctx->count++];
    memset(slot, 0, sizeof(*slot));
    slot->x = (int32_t)mi.rcMonitor.left;
    slot->y = (int32_t)mi.rcMonitor.top;
    slot->width = w;
    slot->height = h;

    UINT dx = 96u, dy = 96u;
    if (SUCCEEDED(GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dx, &dy))) {
        slot->dpi_x = (uint32_t)dx;
        slot->dpi_y = (uint32_t)dy;
    } else {
        slot->dpi_x = 96u;
        slot->dpi_y = 96u;
    }

    slot->is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) ? 1u : 0u;
    slot->is_focused = (ctx->fg_mon != NULL && hmon == ctx->fg_mon) ? 1u : 0u;

    const wchar_t *dev = mi.szDevice;
    if (wcsncmp(dev, L"\\\\.\\", 4) == 0) {
        dev += 4;
    }
    slot->name_len = wide_to_utf8_buf(dev, slot->name, WIN_MON_NAME_CAP);
    return TRUE;
}

int32_t win_desktop_list_monitors(WinMonitorRaw *out, uint32_t cap) {
    ensure_dpi_aware();
    if (!out || cap == 0u) {
        return WIN_ERR_INVALID;
    }
    HWND fg = GetForegroundWindow();
    HMONITOR fg_mon = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) : NULL;
    MonitorEnumCtx ctx = {
        .out = out,
        .cap = cap,
        .count = 0u,
        .fg_mon = fg_mon,
    };
    if (!EnumDisplayMonitors(NULL, NULL, enum_monitor_cb, (LPARAM)&ctx) && ctx.count == 0u) {
        return WIN_ERR_GENERIC;
    }
    return (int32_t)ctx.count;
}

// -----------------------------------------------------------------------------
// Window enumeration & live bounds
// -----------------------------------------------------------------------------

typedef struct WindowEnumCtx {
    WinWindowRaw *out;
    uint32_t      cap;
    uint32_t      count;
    HWND          fg;
} WindowEnumCtx;

static uint32_t query_process_basename_utf8(DWORD pid, uint8_t *dst, uint32_t cap) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) {
        return 0u;
    }
    wchar_t path[512];
    DWORD len = (DWORD)(sizeof(path) / sizeof(path[0]));
    uint32_t out_len = 0u;
    if (QueryFullProcessImageNameW(proc, 0, path, &len) && len > 0) {
        const wchar_t *base = path;
        for (const wchar_t *p = path; *p != L'\0'; ++p) {
            if (*p == L'\\' || *p == L'/') {
                base = p + 1;
            }
        }
        wchar_t stem[128];
        size_t blen = wcslen(base);
        if (blen >= 4 && _wcsicmp(base + blen - 4, L".exe") == 0) {
            blen -= 4;
        }
        if (blen >= (sizeof(stem) / sizeof(stem[0]))) {
            blen = (sizeof(stem) / sizeof(stem[0])) - 1;
        }
        memcpy(stem, base, blen * sizeof(wchar_t));
        stem[blen] = L'\0';
        out_len = wide_to_utf8_buf(stem, dst, cap);
    }
    CloseHandle(proc);
    return out_len;
}

static BOOL CALLBACK enum_window_cb(HWND hwnd, LPARAM lparam) {
    WindowEnumCtx *ctx = (WindowEnumCtx *)lparam;
    if (ctx->count >= ctx->cap) {
        return FALSE;
    }
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return TRUE;
    }
    if (is_window_cloaked(hwnd)) {
        return TRUE;
    }

    LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex_style & WS_EX_TOOLWINDOW) && !(ex_style & WS_EX_APPWINDOW)) {
        return TRUE;
    }

    int title_wlen = GetWindowTextLengthW(hwnd);
    if (title_wlen <= 0) {
        return TRUE;
    }

    RECT rc;
    uint32_t w = 0u, h = 0u;
    if (!get_window_bounds(hwnd, &rc) || !rect_dims_valid(&rc, &w, &h)) {
        return TRUE;
    }

    WinWindowRaw *slot = &ctx->out[ctx->count++];
    memset(slot, 0, sizeof(*slot));
    slot->hwnd = (uint64_t)(uintptr_t)hwnd;
    slot->x = (int32_t)rc.left;
    slot->y = (int32_t)rc.top;
    slot->width = w;
    slot->height = h;

    DWORD pid = 0;
    (void)GetWindowThreadProcessId(hwnd, &pid);
    slot->pid = (uint32_t)pid;
    slot->focused = (hwnd == ctx->fg) ? 1u : 0u;

    wchar_t wtitle[256];
    int got = GetWindowTextW(hwnd, wtitle, (int)(sizeof(wtitle) / sizeof(wtitle[0])));
    if (got > 0) {
        slot->title_len = wide_to_utf8_buf(wtitle, slot->title, WIN_TITLE_CAP);
    }
    slot->app_id_len = query_process_basename_utf8(pid, slot->app_id, WIN_APP_ID_CAP);
    return TRUE;
}

int32_t win_desktop_list_windows(WinWindowRaw *out, uint32_t cap) {
    ensure_dpi_aware();
    if (!out || cap == 0u) {
        return WIN_ERR_INVALID;
    }
    WindowEnumCtx ctx = {
        .out = out,
        .cap = cap,
        .count = 0u,
        .fg = GetForegroundWindow(),
    };
    if (!EnumWindows(enum_window_cb, (LPARAM)&ctx) && ctx.count == 0u) {
        return WIN_ERR_GENERIC;
    }
    return (int32_t)ctx.count;
}

int32_t win_desktop_focus_window(uint64_t hwnd_val) {
    ensure_dpi_aware();
    HWND hwnd = (HWND)(uintptr_t)hwnd_val;
    if (!hwnd || !IsWindow(hwnd)) {
        return WIN_ERR_NOTFOUND;
    }
    if (IsIconic(hwnd)) {
        (void)ShowWindowAsync(hwnd, SW_RESTORE);
    }
    if (GetForegroundWindow() == hwnd) {
        return WIN_OK;
    }
    if (SetForegroundWindow(hwnd)) {
        return WIN_OK;
    }
    // Non-blocking foreground unlock: send a zero-delta mouse move so Windows grants
    // SetForegroundWindow without AttachThreadInput (which deadlocks hung queues).
    INPUT nudge;
    memset(&nudge, 0, sizeof(nudge));
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    (void)SendInput(1u, &nudge, sizeof(INPUT));
    (void)SetForegroundWindow(hwnd);
    return WIN_OK;
}

int32_t win_desktop_get_window_rect(
    uint64_t  hwnd_val,
    int32_t  *out_x,
    int32_t  *out_y,
    uint32_t *out_w,
    uint32_t *out_h,
    uint32_t *out_focused
) {
    ensure_dpi_aware();
    HWND hwnd = (HWND)(uintptr_t)hwnd_val;
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return WIN_ERR_NOTFOUND;
    }
    RECT rc;
    uint32_t w = 0u, h = 0u;
    if (!get_window_bounds(hwnd, &rc) || !rect_dims_valid(&rc, &w, &h)) {
        return WIN_ERR_NOTFOUND;
    }
    if (out_x) *out_x = (int32_t)rc.left;
    if (out_y) *out_y = (int32_t)rc.top;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    if (out_focused) *out_focused = (GetForegroundWindow() == hwnd) ? 1u : 0u;
    return WIN_OK;
}

// -----------------------------------------------------------------------------
// Capture: DXGI Desktop Duplication (60+ fps + dirty rects) with GDI BitBlt fallback
// -----------------------------------------------------------------------------

int32_t win_desktop_capture_rect_ex(
    int32_t     x,
    int32_t     y,
    uint32_t    width,
    uint32_t    height,
    uint8_t    *out_rgba,
    uint64_t    out_cap,
    WinRectRaw *out_dirty,
    uint32_t    dirty_cap,
    uint32_t   *out_dirty_count,
    uint32_t   *out_used_dxgi
) {
    ensure_dpi_aware();
    if (out_dirty_count) *out_dirty_count = 0u;
    if (out_used_dxgi) *out_used_dxgi = 0u;
    if (!out_rgba || width == 0u || height == 0u || width > WIN_MAX_DIM || height > WIN_MAX_DIM) {
        return WIN_ERR_INVALID;
    }
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (out_cap < pixels * 4u) {
        return WIN_ERR_INVALID;
    }

    uint32_t dirty_count = 0u;
    if (win_dxgi_try_capture_rect(x, y, width, height, out_rgba, out_dirty, dirty_cap, &dirty_count)) {
        if (out_dirty_count) *out_dirty_count = dirty_count;
        if (out_used_dxgi) *out_used_dxgi = 1u;
        return WIN_OK;
    }

    HDC screen_dc = GetDC(NULL);
    if (!screen_dc) {
        return WIN_ERR_GENERIC;
    }
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (!mem_dc) {
        ReleaseDC(NULL, screen_dc);
        return WIN_ERR_GENERIC;
    }

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)width;
    bmi.bmiHeader.biHeight = -(LONG)height; // safe: height <= WIN_MAX_DIM (32768)
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem_dc);
        ReleaseDC(NULL, screen_dc);
        return WIN_ERR_GENERIC;
    }

    HGDIOBJ old_obj = SelectObject(mem_dc, bmp);
    BOOL ok = BitBlt(
        mem_dc, 0, 0, (int)width, (int)height,
        screen_dc, (int)x, (int)y,
        SRCCOPY | CAPTUREBLT
    );

    if (ok) {
        const uint8_t *src = (const uint8_t *)bits;
        for (uint64_t i = 0; i < pixels; ++i) {
            uint64_t off = i * 4u;
            out_rgba[off + 0u] = src[off + 2u]; // R
            out_rgba[off + 1u] = src[off + 1u]; // G
            out_rgba[off + 2u] = src[off + 0u]; // B
            out_rgba[off + 3u] = 255u;          // A (opaque)
        }
    }

    SelectObject(mem_dc, old_obj);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
    return ok ? WIN_OK : WIN_ERR_GENERIC;
}

// -----------------------------------------------------------------------------
// Win32 SendInput mouse & keyboard primitives
// -----------------------------------------------------------------------------

static void screen_to_abs_virtual(int32_t sx, int32_t sy, LONG *out_dx, LONG *out_dy) {
    int32_t vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int32_t vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int32_t vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int32_t vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 1) vw = 1;
    if (vh <= 1) vh = 1;

    // Cast to double before subtracting to avoid signed int32 overflow.
    double nx = (((double)sx - (double)vx) + 0.5) * 65535.0 / (double)vw;
    double ny = (((double)sy - (double)vy) + 0.5) * 65535.0 / (double)vh;
    if (nx < 0.0) nx = 0.0;
    if (nx > 65535.0) nx = 65535.0;
    if (ny < 0.0) ny = 0.0;
    if (ny > 65535.0) ny = 65535.0;
    *out_dx = (LONG)llround(nx);
    *out_dy = (LONG)llround(ny);
}

int32_t win_desktop_mouse_move(int32_t screen_x, int32_t screen_y) {
    ensure_dpi_aware();
    LONG dx = 0, dy = 0;
    screen_to_abs_virtual(screen_x, screen_y, &dx, &dy);
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    return (SendInput(1u, &in, sizeof(INPUT)) == 1u) ? WIN_OK : WIN_ERR_GENERIC;
}

int32_t win_desktop_mouse_button(int32_t screen_x, int32_t screen_y, uint32_t button, uint32_t down) {
    ensure_dpi_aware();
    DWORD btn_flag = 0u;
    switch (button) {
        case WIN_BTN_LEFT:   btn_flag = down ? MOUSEEVENTF_LEFTDOWN   : MOUSEEVENTF_LEFTUP;   break;
        case WIN_BTN_RIGHT:  btn_flag = down ? MOUSEEVENTF_RIGHTDOWN  : MOUSEEVENTF_RIGHTUP;  break;
        case WIN_BTN_MIDDLE: btn_flag = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
        default: return WIN_ERR_INVALID;
    }
    LONG dx = 0, dy = 0;
    screen_to_abs_virtual(screen_x, screen_y, &dx, &dy);
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | btn_flag;
    return (SendInput(1u, &in, sizeof(INPUT)) == 1u) ? WIN_OK : WIN_ERR_GENERIC;
}

int32_t win_desktop_mouse_scroll(int32_t screen_x, int32_t screen_y, int32_t dx_delta, int32_t dy_delta) {
    ensure_dpi_aware();
    if (win_desktop_mouse_move(screen_x, screen_y) != WIN_OK) {
        return WIN_ERR_GENERIC;
    }
    INPUT ins[2];
    UINT count = 0u;
    if (dy_delta != 0) {
        memset(&ins[count], 0, sizeof(INPUT));
        ins[count].type = INPUT_MOUSE;
        ins[count].mi.dwFlags = MOUSEEVENTF_WHEEL;
        // skybleed dy > 0 scrolls down; Win32 WHEEL_DELTA > 0 scrolls up. Negate in uint32_t to avoid INT32_MIN UB.
        ins[count].mi.mouseData = (DWORD)(-(uint32_t)dy_delta);
        count++;
    }
    if (dx_delta != 0) {
        memset(&ins[count], 0, sizeof(INPUT));
        ins[count].type = INPUT_MOUSE;
        ins[count].mi.dwFlags = MOUSEEVENTF_HWHEEL;
        ins[count].mi.mouseData = (DWORD)(uint32_t)dx_delta;
        count++;
    }
    if (count == 0u) {
        return WIN_OK;
    }
    return (SendInput(count, ins, sizeof(INPUT)) == count) ? WIN_OK : WIN_ERR_GENERIC;
}

int32_t win_desktop_send_key(uint16_t vk, uint32_t extended, uint32_t down) {
    ensure_dpi_aware();
    if (vk == 0u) {
        return WIN_ERR_INVALID;
    }
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = (extended ? KEYEVENTF_EXTENDEDKEY : 0u) | (down ? 0u : KEYEVENTF_KEYUP);
    return (SendInput(1u, &in, sizeof(INPUT)) == 1u) ? WIN_OK : WIN_ERR_GENERIC;
}

int32_t win_desktop_type_utf8(const uint8_t *utf8, uint64_t len) {
    ensure_dpi_aware();
    if (len == 0u) {
        return WIN_OK;
    }
    if (!utf8 || len > (uint64_t)INT_MAX) {
        return WIN_ERR_INVALID;
    }
    int wlen = MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, NULL, 0);
    if (wlen <= 0) {
        return WIN_ERR_INVALID;
    }
    wchar_t *wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wbuf) {
        return WIN_ERR_GENERIC;
    }
    int got = MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, wbuf, wlen);
    if (got <= 0) {
        free(wbuf);
        return WIN_ERR_INVALID;
    }

    int32_t status = WIN_OK;
    for (int i = 0; i < got; ++i) {
        wchar_t ch = wbuf[i];
        if (ch == L'\r') {
            continue;
        }
        if (ch == L'\n') {
            if (win_desktop_send_key(VK_RETURN, 0u, 1u) != WIN_OK ||
                win_desktop_send_key(VK_RETURN, 0u, 0u) != WIN_OK) {
                status = WIN_ERR_GENERIC;
                break;
            }
            continue;
        }
        if (ch == L'\t') {
            if (win_desktop_send_key(VK_TAB, 0u, 1u) != WIN_OK ||
                win_desktop_send_key(VK_TAB, 0u, 0u) != WIN_OK) {
                status = WIN_ERR_GENERIC;
                break;
            }
            continue;
        }
        // Keep UTF-16 surrogate pairs atomic in one 4-event SendInput batch.
        if (ch >= 0xD800u && ch <= 0xDBFFu && (i + 1) < got && wbuf[i + 1] >= 0xDC00u && wbuf[i + 1] <= 0xDFFFu) {
            wchar_t lo = wbuf[++i];
            INPUT quad[4];
            memset(quad, 0, sizeof(quad));
            quad[0].type = INPUT_KEYBOARD; quad[0].ki.wScan = (WORD)ch; quad[0].ki.dwFlags = KEYEVENTF_UNICODE;
            quad[1].type = INPUT_KEYBOARD; quad[1].ki.wScan = (WORD)lo; quad[1].ki.dwFlags = KEYEVENTF_UNICODE;
            quad[2].type = INPUT_KEYBOARD; quad[2].ki.wScan = (WORD)ch; quad[2].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            quad[3].type = INPUT_KEYBOARD; quad[3].ki.wScan = (WORD)lo; quad[3].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            if (SendInput(4u, quad, sizeof(INPUT)) != 4u) {
                status = WIN_ERR_GENERIC;
                break;
            }
            continue;
        }
        INPUT pair[2];
        memset(pair, 0, sizeof(pair));
        pair[0].type = INPUT_KEYBOARD;
        pair[0].ki.wScan = (WORD)ch;
        pair[0].ki.dwFlags = KEYEVENTF_UNICODE;

        pair[1].type = INPUT_KEYBOARD;
        pair[1].ki.wScan = (WORD)ch;
        pair[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

        if (SendInput(2u, pair, sizeof(INPUT)) != 2u) {
            status = WIN_ERR_GENERIC;
            break;
        }
    }

    free(wbuf);
    return status;
}
