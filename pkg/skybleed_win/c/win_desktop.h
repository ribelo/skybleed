#ifndef SKYBLEED_WIN_DESKTOP_H
#define SKYBLEED_WIN_DESKTOP_H

#include <stdbool.h>
#include <stdint.h>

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
