// Reflex Sight. Only the pump thread touches the HWND. The caller retains its
// Blood slice until the completion event, never passing a pointer via WM_*.
#include <windows.h>
#include <string.h>
#include "win_desktop.h"

static SRWLOCK lock = SRWLOCK_INIT;
static HANDLE thread, request, complete;
static struct {
    POINT origin;
    SIZE size;
    const uint8_t *bgra;
    BOOL shown;
} frame;

static BOOL paint(HWND window) {
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) return FALSE;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = frame.size.cx;
    info.bmiHeader.biHeight = -frame.size.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ original = dib && bits ? SelectObject(dc, dib) : NULL;
    BOOL ok = FALSE;
    if (original && original != HGDI_ERROR) {
        memcpy(bits, frame.bgra, (size_t)frame.size.cx * frame.size.cy * 4);
        POINT zero = {0};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        ok = UpdateLayeredWindow(window, NULL, &frame.origin, &frame.size, dc, &zero, 0, &blend, ULW_ALPHA);
        SelectObject(dc, original);
    }
    DeleteDC(dc);
    if (dib) DeleteObject(dib);
    return ok;
}

static DWORD WINAPI pump(void *unused) {
    (void)unused;
    DWORD style = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    HWND window = CreateWindowExW(style, L"STATIC", L"skybleed sight", WS_POPUP, 0, 0, 0, 0,
                                  NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!window) return 1;
    // Fail while still hidden: CAPTUREBLT must never feed Sight back into itself.
    if (!SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE)) {
        DestroyWindow(window);
        return 1;
    }
    for (;;) {
        DWORD wait = MsgWaitForMultipleObjectsEx(1, &request, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wait == WAIT_OBJECT_0) {
            if (!frame.bgra) break;
            frame.shown = paint(window);
            ShowWindow(window, frame.shown ? SW_SHOWNOACTIVATE : SW_HIDE);
            SetEvent(complete);
        } else if (wait == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!IsWindow(window)) break;
        } else break;
    }
    DestroyWindow(window);
    return 0;
}

static void close_locked(void) {
    if (thread) {
        frame.bgra = NULL;
        SetEvent(request);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    if (request) CloseHandle(request);
    if (complete) CloseHandle(complete);
    thread = request = complete = NULL;
}

void win_desktop_overlay_close(void) {
    AcquireSRWLockExclusive(&lock);
    close_locked();
    ReleaseSRWLockExclusive(&lock);
}

int32_t win_desktop_overlay(int32_t x, int32_t y, uint32_t w, uint32_t h, const uint8_t *pixels, uint64_t len) {
    if (!pixels || !w || !h || w > WIN_MAX_DIM || h > WIN_MAX_DIM || len != (uint64_t)w * h * 4) return WIN_ERR_INVALID;
    (void)win_desktop_dpi_mode();
    AcquireSRWLockExclusive(&lock);
    if (!thread) {
        request = CreateEventW(NULL, FALSE, FALSE, NULL);
        complete = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (request && complete) thread = CreateThread(NULL, 0, pump, NULL, 0, NULL);
    }
    frame.origin = (POINT){x, y};
    frame.size = (SIZE){(LONG)w, (LONG)h};
    frame.bgra = pixels;
    HANDLE handles[] = {complete, thread};
    BOOL ok = thread && SetEvent(request) && WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 && frame.shown;
    if (!ok) close_locked();
    ReleaseSRWLockExclusive(&lock);
    return ok ? WIN_OK : WIN_ERR_GENERIC;
}
