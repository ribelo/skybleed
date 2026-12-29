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
#include <wchar.h>
#include <signal.h>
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
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        (void)SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
    }
    return TRUE;
}

static void ensure_dpi_aware(void) {
    (void)InitOnceExecuteOnce(&g_dpi_once, init_dpi_cb, NULL, NULL);
}

int32_t win_desktop_dpi_mode(void) {
    ensure_dpi_aware();
    DPI_AWARENESS_CONTEXT ctx = GetThreadDpiAwarenessContext();
    if (AreDpiAwarenessContextsEqual(ctx, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return 3;
    switch (GetAwarenessFromDpiAwarenessContext(ctx)) {
        case DPI_AWARENESS_PER_MONITOR_AWARE: return 2;
        case DPI_AWARENESS_SYSTEM_AWARE: return 1;
        default: return 0;
    }
}

static uint32_t wide_to_utf8_buf(const wchar_t *src, uint8_t *dst, uint32_t cap) {
    if (!dst || !cap) return 0u;
    dst[0] = 0;
    if (!src) return 0u;
    int src_len = (int)wcslen(src);
    if (src_len <= 0) {
        return 0u;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, src, src_len, (char *)dst, (int)cap, NULL, NULL);
    if (n > 0) {
        if ((uint32_t)n < cap) dst[n] = 0;
        return (uint32_t)n;
    }
    dst[0] = 0; // A failed conversion may have written a prefix.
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
    if (copy < cap) dst[copy] = 0;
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
    wchar_t local[512];
    wchar_t *path = local;
    DWORD len = ARRAYSIZE(local);
    BOOL found = QueryFullProcessImageNameW(proc, 0, path, &len);
    if (!found && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        len = 32768;
        path = malloc(len * sizeof(*path));
        found = path && QueryFullProcessImageNameW(proc, 0, path, &len);
    }
    uint32_t out_len = 0u;
    if (found && len > 0) {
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
    if (path != local) free(path);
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
    SetLastError(0);
    if (SetForegroundWindow(hwnd)) return WIN_OK;
    DWORD error = GetLastError();
    return error && error <= INT_MAX ? (int32_t)error : WIN_ERR_GENERIC;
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
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd) || is_window_cloaked(hwnd)) {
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
    if (!old_obj || old_obj == HGDI_ERROR) {
        DeleteDC(mem_dc);
        DeleteObject(bmp);
        ReleaseDC(NULL, screen_dc);
        return WIN_ERR_GENERIC;
    }
    BOOL ok = BitBlt(
        mem_dc, 0, 0, (int)width, (int)height,
        screen_dc, (int)x, (int)y,
        SRCCOPY | CAPTUREBLT
    );

    if (ok) {
        GdiFlush();
        if (out_dirty && dirty_cap && out_dirty_count) {
            out_dirty[0] = (WinRectRaw){0, 0, width, height};
            *out_dirty_count = 1;
        }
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

// Each successful down has a matching up on this stack, even between Blood
// calls. Serialize SendInput and accounting with the console control thread.
static SRWLOCK input_lock = SRWLOCK_INIT;
static INIT_ONCE hooks = INIT_ONCE_STATIC_INIT;
#define WIN_MAX_UNICODE 2u // One UTF-16 pair, even after repeated short writes.
#define WIN_MAX_HELD (256u + 3u + WIN_MAX_UNICODE)
static INPUT releases[WIN_MAX_HELD];
static UINT held;
static bool hooks_ready;
static volatile sig_atomic_t stopping;
static volatile LONG shutting_down;

static bool stop_requested(void) {
    return stopping || InterlockedCompareExchange(&shutting_down, 0, 0);
}

static void release_locked(void) {
    for (UINT n = held; n > 0; --n) {
        if (SendInput(1, &releases[n - 1], sizeof(INPUT)) == 1) {
            memmove(&releases[n - 1], &releases[n], (held - n) * sizeof(INPUT));
            --held;
        }
    }
}

static void emergency_release(void) {
    InterlockedExchange(&shutting_down, 1);
    if (!TryAcquireSRWLockExclusive(&input_lock)) return;
    release_locked();
    ReleaseSRWLockExclusive(&input_lock);
}

static BOOL WINAPI console_stop(DWORD event) {
    (void)event;
    emergency_release();
    return FALSE; // Continue the normal console shutdown chain.
}

static void signal_stop(int sig) {
    // A CRT signal can interrupt the lock owner. No Win32 or CRT cleanup here.
    stopping = 1;
    _Exit(128 + sig);
}

static BOOL CALLBACK install_hooks(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    hooks_ready = atexit(emergency_release) == 0 && signal(SIGTERM, signal_stop) != SIG_ERR &&
                  signal(SIGABRT, signal_stop) != SIG_ERR && SetConsoleCtrlHandler(console_stop, TRUE);
    return TRUE; // Publish failure too: never register the same handlers twice.
}

static void record_input(INPUT in) {
    bool down;
    if (in.type == INPUT_KEYBOARD) {
        down = !(in.ki.dwFlags & KEYEVENTF_KEYUP);
        in.ki.dwFlags |= KEYEVENTF_KEYUP;
    } else {
        DWORD flags = in.mi.dwFlags;
        down = (flags & (MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_RIGHTDOWN | MOUSEEVENTF_MIDDLEDOWN)) != 0;
        if (flags & (MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_LEFTUP)) in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        else if (flags & (MOUSEEVENTF_RIGHTDOWN | MOUSEEVENTF_RIGHTUP)) in.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
        else if (flags & (MOUSEEVENTF_MIDDLEDOWN | MOUSEEVENTF_MIDDLEUP)) in.mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
        else return;
    }
    UINT unicode = 0;
    UINT oldest = 0;
    for (UINT i = 0; i < held; ++i) {
        const INPUT *up = &releases[i];
        if (up->type != in.type) continue;
        if (up->type == INPUT_KEYBOARD && (up->ki.dwFlags & KEYEVENTF_UNICODE)) {
            if (unicode++ == 0) oldest = i;
        }
        if (in.type == INPUT_KEYBOARD ? up->ki.wVk != in.ki.wVk || (!in.ki.wVk && up->ki.wScan != in.ki.wScan)
                                      : up->mi.dwFlags != in.mi.dwFlags) continue;
        if (!down) {
            --held;
            memmove(&releases[i], &releases[i + 1], (held - i) * sizeof(INPUT));
        }
        return;
    }
    if (!down) return;
    if (in.type == INPUT_KEYBOARD && (in.ki.dwFlags & KEYEVENTF_UNICODE) && unicode >= WIN_MAX_UNICODE) {
        // Never evict a VK or button to make room for a Unicode packet.
        --held;
        memmove(&releases[oldest], &releases[oldest + 1], (held - oldest) * sizeof(INPUT));
    }
    if (held < WIN_MAX_HELD) releases[held++] = in;
}

static int32_t dispatch(INPUT *batch, UINT count) {
    if (!InitOnceExecuteOnce(&hooks, install_hooks, NULL, NULL) || !hooks_ready) return WIN_ERR_GENERIC;
    AcquireSRWLockExclusive(&input_lock);
    // A typed control must not release a persistent Tab/Enter or turn into
    // a shortcut. Use a Unicode packet instead of the usual VK pair then.
    if (count == 2 && batch[0].type == INPUT_KEYBOARD &&
        (batch[0].ki.wVk == VK_RETURN || batch[0].ki.wVk == VK_TAB)) {
        for (UINT i = 0; i < held; ++i) {
            if (releases[i].type != INPUT_KEYBOARD) continue;
            WORD vk = releases[i].ki.wVk;
            if (vk != batch[0].ki.wVk && vk != VK_SHIFT && vk != VK_MENU && vk != VK_CONTROL && vk != VK_LWIN) continue;
            batch[0].ki.wScan = batch[0].ki.wVk;
            batch[0].ki.wVk = 0;
            batch[0].ki.dwFlags = KEYEVENTF_UNICODE;
            batch[1] = batch[0];
            batch[1].ki.dwFlags |= KEYEVENTF_KEYUP;
            break;
        }
    }
    SetLastError(0);
    UINT sent = stop_requested() ? 0 : SendInput(count, batch, sizeof(INPUT));
    DWORD error = GetLastError(); // UIPI can refuse input without setting an error.
    for (UINT i = 0; i < sent; ++i) record_input(batch[i]);
    bool stopped = stop_requested();
    if (stopped || sent != count) release_locked();
    ReleaseSRWLockExclusive(&input_lock);
    // Cover a console handler racing the final check while we owned the lock.
    if (!stopped && stop_requested()) {
        emergency_release();
        stopped = true;
    }
    if (stopped) return WIN_ERR_GENERIC;
    if (sent == count) return WIN_OK;
    return error && error <= INT_MAX ? (int32_t)error : WIN_ERR_GENERIC;
}

static INPUT move_to(int32_t x, int32_t y) {
    ensure_dpi_aware();
    INPUT in = {.type = INPUT_MOUSE};
    screen_to_abs_virtual(x, y, &in.mi.dx, &in.mi.dy);
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    return in;
}

int32_t win_desktop_mouse_move(int32_t x, int32_t y) {
    INPUT in = move_to(x, y);
    return dispatch(&in, 1);
}

int32_t win_desktop_mouse_button(int32_t x, int32_t y, uint32_t button, uint32_t down, uint32_t positioned) {
    INPUT in = {.type = INPUT_MOUSE};
    if (positioned) in = move_to(x, y);
    switch (button) {
        case WIN_BTN_LEFT: in.mi.dwFlags |= down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
        case WIN_BTN_RIGHT: in.mi.dwFlags |= down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
        case WIN_BTN_MIDDLE: in.mi.dwFlags |= down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
        default: return WIN_ERR_INVALID;
    }
    return dispatch(&in, 1);
}

int32_t win_desktop_mouse_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy) {
    INPUT batch[3] = {move_to(x, y), {.type = INPUT_MOUSE}, {.type = INPUT_MOUSE}};
    UINT count = 1;
    if (dy) {
        batch[count].mi.dwFlags = MOUSEEVENTF_WHEEL;
        batch[count++].mi.mouseData = 0u - (uint32_t)dy;
    }
    if (dx) {
        batch[count].mi.dwFlags = MOUSEEVENTF_HWHEEL;
        batch[count++].mi.mouseData = (DWORD)dx;
    }
    return dispatch(batch, count);
}

static INPUT key_input(WORD vk, WORD scan, DWORD flags) {
    INPUT in = {.type = INPUT_KEYBOARD};
    in.ki.wVk = vk;
    in.ki.wScan = scan;
    in.ki.dwFlags = flags;
    return in;
}

int32_t win_desktop_send_key(uint16_t vk, uint32_t extended, uint32_t down) {
    if (!vk || vk >= 256) return WIN_ERR_INVALID;
    INPUT in = key_input(vk, (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC),
                         (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP));
    return dispatch(&in, 1);
}

int32_t win_desktop_type_utf8(const uint8_t *utf8, uint64_t len) {
    if (!len) return WIN_OK;
    if (!utf8 || len > INT_MAX) return WIN_ERR_INVALID;
    wchar_t *text = malloc(len * sizeof(wchar_t));
    if (!text) return WIN_ERR_GENERIC;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)utf8, (int)len, text, (int)len);
    int32_t status = n ? WIN_OK : WIN_ERR_INVALID;
    for (int i = 0; i < n && status == WIN_OK; ++i) {
        WORD ch = text[i];
        if (ch == L'\r' && i + 1 < n && text[i + 1] == L'\n') continue;
        INPUT batch[4];
        UINT count = 1;
        if (ch == L'\n' || ch == L'\r' || ch == L'\t') {
            WORD vk = ch == L'\t' ? VK_TAB : VK_RETURN;
            batch[0] = key_input(vk, (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC), 0);
        } else {
            if (ch >= 0xd800 && ch <= 0xdfff) {
                if (ch <= 0xdbff && i + 1 < n && text[i + 1] >= 0xdc00 && text[i + 1] <= 0xdfff)
                    batch[count++] = key_input(0, text[++i], KEYEVENTF_UNICODE);
                else ch = 0xfffd;
            }
            batch[0] = key_input(0, ch, KEYEVENTF_UNICODE);
        }
        for (UINT j = 0; j < count; ++j) {
            batch[j + count] = batch[j];
            batch[j + count].ki.dwFlags |= KEYEVENTF_KEYUP;
        }
        status = dispatch(batch, count * 2);
    }
    free(text);
    return status;
}
