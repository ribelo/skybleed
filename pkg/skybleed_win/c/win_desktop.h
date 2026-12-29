#ifndef SKYBLEED_WIN_DESKTOP_H
#define SKYBLEED_WIN_DESKTOP_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define WIN_OK            0
#define WIN_ERR_GENERIC  -1
#define WIN_ERR_NOTFOUND -2
#define WIN_ERR_INVALID  -3

#define WIN_MAX_DIM       32768u
#define WIN_MON_NAME_CAP  64u
#define WIN_TITLE_CAP     256u
#define WIN_APP_ID_CAP    128u

#define WIN_BTN_LEFT      0u
#define WIN_BTN_RIGHT     1u
#define WIN_BTN_MIDDLE    2u

typedef struct WinRectRaw {
    int32_t  x;
    int32_t  y;
    uint32_t width;
    uint32_t height;
} WinRectRaw;

// All fixed UTF-8 fields are byte-counted by *_len. A full buffer has no
// trailing NUL. Consumers must always use the supplied length.
typedef struct WinMonitorRaw {
    int32_t  x;
    int32_t  y;
    uint32_t width;
    uint32_t height;
    uint32_t dpi_x;
    uint32_t dpi_y;
    uint32_t is_primary;
    uint32_t is_focused;
    uint32_t name_len;
    uint8_t  name[WIN_MON_NAME_CAP];
} WinMonitorRaw;

typedef struct WinWindowRaw {
    uint64_t hwnd;
    int32_t  x;
    int32_t  y;
    uint32_t width;
    uint32_t height;
    uint32_t pid;
    uint32_t focused;
    uint32_t title_len;
    uint32_t app_id_len;
    uint8_t  title[WIN_TITLE_CAP];
    uint8_t  app_id[WIN_APP_ID_CAP];
} WinWindowRaw;

// Offsets of the @repr(C) types in win_client.blood. Overlay pixels are a byte slice.
_Static_assert(sizeof(WinRectRaw) == 16, "WinRectRaw ABI size");
_Static_assert(offsetof(WinRectRaw, x) == 0, "WinRectRaw.x");
_Static_assert(offsetof(WinRectRaw, y) == 4, "WinRectRaw.y");
_Static_assert(offsetof(WinRectRaw, width) == 8, "WinRectRaw.width");
_Static_assert(offsetof(WinRectRaw, height) == 12, "WinRectRaw.height");

_Static_assert(sizeof(WinMonitorRaw) == 100, "WinMonitorRaw ABI size");
_Static_assert(offsetof(WinMonitorRaw, x) == 0, "WinMonitorRaw.x");
_Static_assert(offsetof(WinMonitorRaw, y) == 4, "WinMonitorRaw.y");
_Static_assert(offsetof(WinMonitorRaw, width) == 8, "WinMonitorRaw.width");
_Static_assert(offsetof(WinMonitorRaw, height) == 12, "WinMonitorRaw.height");
_Static_assert(offsetof(WinMonitorRaw, dpi_x) == 16, "WinMonitorRaw.dpi_x");
_Static_assert(offsetof(WinMonitorRaw, dpi_y) == 20, "WinMonitorRaw.dpi_y");
_Static_assert(offsetof(WinMonitorRaw, is_primary) == 24, "WinMonitorRaw.is_primary");
_Static_assert(offsetof(WinMonitorRaw, is_focused) == 28, "WinMonitorRaw.is_focused");
_Static_assert(offsetof(WinMonitorRaw, name_len) == 32, "WinMonitorRaw.name_len");
_Static_assert(offsetof(WinMonitorRaw, name) == 36, "WinMonitorRaw.name");

_Static_assert(sizeof(WinWindowRaw) == 424, "WinWindowRaw ABI size");
_Static_assert(offsetof(WinWindowRaw, hwnd) == 0, "WinWindowRaw.hwnd");
_Static_assert(offsetof(WinWindowRaw, x) == 8, "WinWindowRaw.x");
_Static_assert(offsetof(WinWindowRaw, y) == 12, "WinWindowRaw.y");
_Static_assert(offsetof(WinWindowRaw, width) == 16, "WinWindowRaw.width");
_Static_assert(offsetof(WinWindowRaw, height) == 20, "WinWindowRaw.height");
_Static_assert(offsetof(WinWindowRaw, pid) == 24, "WinWindowRaw.pid");
_Static_assert(offsetof(WinWindowRaw, focused) == 28, "WinWindowRaw.focused");
_Static_assert(offsetof(WinWindowRaw, title_len) == 32, "WinWindowRaw.title_len");
_Static_assert(offsetof(WinWindowRaw, app_id_len) == 36, "WinWindowRaw.app_id_len");
_Static_assert(offsetof(WinWindowRaw, title) == 40, "WinWindowRaw.title");
_Static_assert(offsetof(WinWindowRaw, app_id) == 296, "WinWindowRaw.app_id");

bool win_dxgi_try_capture_rect(
    int32_t     x,
    int32_t     y,
    uint32_t    width,
    uint32_t    height,
    uint8_t    *out_rgba,
    WinRectRaw *out_dirty,
    uint32_t    dirty_cap,
    uint32_t   *out_dirty_count
);

// Effective awareness: 0 unaware, 1 system, 2 per-monitor, 3 per-monitor V2.
int32_t win_desktop_dpi_mode(void);
int32_t win_desktop_list_monitors(WinMonitorRaw *, uint32_t);
int32_t win_desktop_list_windows(WinWindowRaw *, uint32_t);
int32_t win_desktop_focus_window(uint64_t);
int32_t win_desktop_get_window_rect(uint64_t, int32_t *, int32_t *, uint32_t *, uint32_t *, uint32_t *);
int32_t win_desktop_capture_rect_ex(int32_t, int32_t, uint32_t, uint32_t, uint8_t *, uint64_t,
                                    WinRectRaw *, uint32_t, uint32_t *, uint32_t *);
int32_t win_desktop_mouse_move(int32_t, int32_t);
int32_t win_desktop_mouse_button(int32_t, int32_t, uint32_t, uint32_t, uint32_t);
int32_t win_desktop_mouse_scroll(int32_t, int32_t, int32_t, int32_t);
int32_t win_desktop_send_key(uint16_t, uint32_t, uint32_t);
int32_t win_desktop_type_utf8(const uint8_t *, uint64_t);
int32_t win_desktop_overlay(int32_t, int32_t, uint32_t, uint32_t, const uint8_t *, uint64_t);
void win_desktop_overlay_close(void);
#endif
