#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct { int32_t x, y; uint32_t width, height, scale_x120; } MacRectRaw;
typedef struct { uint32_t display_id; MacRectRaw bounds; } MacDisplayRaw;
typedef struct {
    uint32_t window_id;
    int32_t pid;
    MacRectRaw bounds;
    uint32_t focused, start, title, end;
} MacWindowRaw;
_Static_assert(sizeof(MacRectRaw) == 20 && sizeof(MacDisplayRaw) == 24 && sizeof(MacWindowRaw) == 44, "Blood ABI");

int32_t sky_mac_displays(MacDisplayRaw *, size_t);
int32_t sky_mac_windows(MacWindowRaw *, size_t, uint8_t *, size_t);
uint32_t sky_mac_permissions(void);
int32_t sky_mac_capture(uint32_t, uint32_t, uint32_t, uint32_t, uint8_t *, size_t);
int32_t sky_mac_focus(uint32_t, int32_t, const MacRectRaw *);
int32_t sky_mac_input(uint32_t, uint32_t, uint32_t, double, double, double, double, const uint16_t *, size_t);
int32_t sky_mac_overlay(const MacRectRaw *, const uint8_t *, size_t);
void sky_mac_pump(void);
