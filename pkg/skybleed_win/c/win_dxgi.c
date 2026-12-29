// DXGI Desktop Duplication (IDXGIOutputDuplication) capture backend with hardware dirty rects
// and automatic fallback to GDI BitBlt on HDR/10-bit/rotated/RDP/lock/multi-adapter spans.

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
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include <windows.h>
#include <d3d11.h>
#include <shellscalingapi.h>
#include <dxgi1_2.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "win_desktop.h"

#define WIN_DXGI_MAX_OUTPUTS 16u

typedef struct DxgiOutputSlot {
    bool                    active;
    bool                    has_frame;
    IDXGIOutput            *output;
    DXGI_OUTPUT_DESC        desc;
    UINT                    dpi_x, dpi_y;
    uint32_t                mon_w;
    uint32_t                mon_h;
    ID3D11Device           *dev;
    ID3D11DeviceContext    *ctx;
    IDXGIOutputDuplication *dupl;
    ID3D11Texture2D        *staging;
    uint8_t                *last_rgba;
    uint64_t                last_cap;
} DxgiOutputSlot;

static SRWLOCK        g_dxgi_lock = SRWLOCK_INIT;
static DxgiOutputSlot g_dxgi_slots[WIN_DXGI_MAX_OUTPUTS];

static void dxgi_slot_reset(DxgiOutputSlot *s) {
    if (!s) return;
    if (s->dupl)      { IDXGIOutputDuplication_Release(s->dupl); s->dupl = NULL; }
    if (s->output)    { IDXGIOutput_Release(s->output); s->output = NULL; }
    if (s->staging)   { ID3D11Texture2D_Release(s->staging); s->staging = NULL; }
    if (s->ctx)       { ID3D11DeviceContext_Release(s->ctx); s->ctx = NULL; }
    if (s->dev)       { ID3D11Device_Release(s->dev); s->dev = NULL; }
    if (s->last_rgba) { free(s->last_rgba); s->last_rgba = NULL; }
    s->last_cap = 0;
    s->has_frame = false;
    s->active = false;
}

static DxgiOutputSlot *dxgi_find_or_init_slot(HMONITOR monitor, const RECT *bounds) {
    UINT dpi_x = 0, dpi_y = 0;
    (void)GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y);
    for (uint32_t i = 0; i < WIN_DXGI_MAX_OUTPUTS; ++i) {
        DxgiOutputSlot *slot = &g_dxgi_slots[i];
        if (!slot->active) continue;
        DXGI_OUTPUT_DESC live;
        if (FAILED(IDXGIOutput_GetDesc(slot->output, &live)) || !live.AttachedToDesktop ||
            live.Monitor != slot->desc.Monitor || live.Rotation != slot->desc.Rotation ||
            !EqualRect(&live.DesktopCoordinates, &slot->desc.DesktopCoordinates)) {
            dxgi_slot_reset(slot);
            continue;
        }
        if (live.Monitor != monitor) continue;
        if (EqualRect(&live.DesktopCoordinates, bounds) && dpi_x == slot->dpi_x && dpi_y == slot->dpi_y)
            return slot;
        dxgi_slot_reset(slot);
    }

    IDXGIFactory1 *factory = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory)) || !factory) {
        return NULL;
    }

    DxgiOutputSlot *chosen = NULL;
    for (UINT a = 0; !chosen; ++a) {
        IDXGIAdapter1 *adapter = NULL;
        HRESULT ahr = IDXGIFactory1_EnumAdapters1(factory, a, &adapter);
        if (FAILED(ahr) || !adapter) {
            break;
        }

        for (UINT o = 0; !chosen; ++o) {
            IDXGIOutput *output = NULL;
            HRESULT ohr = IDXGIAdapter1_EnumOutputs(adapter, o, &output);
            if (FAILED(ohr) || !output) {
                break;
            }

            DXGI_OUTPUT_DESC desc;
            memset(&desc, 0, sizeof(desc));
            // Only duplicate unrotated outputs; rotated displays fall back cleanly to GDI BitBlt.
            if (SUCCEEDED(IDXGIOutput_GetDesc(output, &desc)) &&
                desc.AttachedToDesktop && desc.Monitor == monitor && EqualRect(&desc.DesktopCoordinates, bounds) &&
                desc.Rotation == DXGI_MODE_ROTATION_IDENTITY) {
                int64_t mw64 = (int64_t)desc.DesktopCoordinates.right - (int64_t)desc.DesktopCoordinates.left;
                int64_t mh64 = (int64_t)desc.DesktopCoordinates.bottom - (int64_t)desc.DesktopCoordinates.top;
                if (mw64 > 0 && mh64 > 0 && mw64 <= (int64_t)WIN_MAX_DIM && mh64 <= (int64_t)WIN_MAX_DIM) {
                    uint32_t mw = (uint32_t)mw64;
                    uint32_t mh = (uint32_t)mh64;
                    {
                        DxgiOutputSlot *slot = NULL;
                        for (uint32_t i = 0; i < WIN_DXGI_MAX_OUTPUTS; ++i) {
                            if (!g_dxgi_slots[i].active) {
                                slot = &g_dxgi_slots[i];
                                break;
                            }
                        }
                        if (!slot) {
                            dxgi_slot_reset(&g_dxgi_slots[0]);
                            slot = &g_dxgi_slots[0];
                        }

                        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
                        ID3D11Device *dev = NULL;
                        ID3D11DeviceContext *ctx = NULL;
                        HRESULT hr = D3D11CreateDevice(
                            (IDXGIAdapter *)adapter,
                            D3D_DRIVER_TYPE_UNKNOWN,
                            NULL,
                            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                            NULL, 0,
                            D3D11_SDK_VERSION,
                            &dev, &fl, &ctx
                        );
                        if (SUCCEEDED(hr) && dev && ctx) {
                            IDXGIOutput1 *out1 = NULL;
                            hr = IDXGIOutput_QueryInterface(output, &IID_IDXGIOutput1, (void **)&out1);
                            if (SUCCEEDED(hr) && out1) {
                                IDXGIOutputDuplication *dupl = NULL;
                                hr = IDXGIOutput1_DuplicateOutput(out1, (IUnknown *)dev, &dupl);
                                IDXGIOutput1_Release(out1);
                                if (SUCCEEDED(hr) && dupl) {
                                    D3D11_TEXTURE2D_DESC td;
                                    memset(&td, 0, sizeof(td));
                                    td.Width = mw;
                                    td.Height = mh;
                                    td.MipLevels = 1;
                                    td.ArraySize = 1;
                                    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                                    td.SampleDesc.Count = 1;
                                    td.Usage = D3D11_USAGE_STAGING;
                                    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

                                    ID3D11Texture2D *staging = NULL;
                                    hr = ID3D11Device_CreateTexture2D(dev, &td, NULL, &staging);
                                    uint64_t need = (uint64_t)mw * (uint64_t)mh * 4u;
                                    uint8_t *buf = SUCCEEDED(hr) ? (uint8_t *)malloc((size_t)need) : NULL;
                                    if (SUCCEEDED(hr) && staging && buf) {
                                        slot->active = true;
                                        slot->has_frame = false;
                                        IDXGIOutput_AddRef(output);
                                        slot->output = output;
                                        slot->desc = desc;
                                        slot->dpi_x = dpi_x;
                                        slot->dpi_y = dpi_y;
                                        slot->mon_w = mw;
                                        slot->mon_h = mh;
                                        slot->dev = dev;
                                        slot->ctx = ctx;
                                        slot->dupl = dupl;
                                        slot->staging = staging;
                                        slot->last_rgba = buf;
                                        slot->last_cap = need;
                                        chosen = slot;
                                    } else {
                                        if (buf) free(buf);
                                        if (staging) ID3D11Texture2D_Release(staging);
                                        IDXGIOutputDuplication_Release(dupl);
                                        ID3D11DeviceContext_Release(ctx);
                                        ID3D11Device_Release(dev);
                                    }
                                } else {
                                    ID3D11DeviceContext_Release(ctx);
                                    ID3D11Device_Release(dev);
                                }
                            } else {
                                ID3D11DeviceContext_Release(ctx);
                                ID3D11Device_Release(dev);
                            }
                        }
                    }
                }
            }
            IDXGIOutput_Release(output);
        }
        IDXGIAdapter1_Release(adapter);
    }

    IDXGIFactory1_Release(factory);
    return chosen;
}

static void push_clipped_dirty(
    const RECT *mon_rc,
    int32_t rel_x, int32_t rel_y, uint32_t req_w, uint32_t req_h,
    WinRectRaw *out_dirty, uint32_t dirty_cap, uint32_t *io_count
) {
    if (!out_dirty || !io_count || *io_count >= dirty_cap) return;
    int64_t l = (int64_t)mon_rc->left - (int64_t)rel_x;
    int64_t t = (int64_t)mon_rc->top - (int64_t)rel_y;
    int64_t r = (int64_t)mon_rc->right - (int64_t)rel_x;
    int64_t b = (int64_t)mon_rc->bottom - (int64_t)rel_y;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (int64_t)req_w) r = (int64_t)req_w;
    if (b > (int64_t)req_h) b = (int64_t)req_h;
    if (r <= l || b <= t) return;

    WinRectRaw *slot = &out_dirty[(*io_count)++];
    slot->x = (int32_t)l;
    slot->y = (int32_t)t;
    slot->width = (uint32_t)(r - l);
    slot->height = (uint32_t)(b - t);
}

static void push_full_dirty(uint32_t w, uint32_t h, WinRectRaw *out_dirty, uint32_t dirty_cap, uint32_t *io_count) {
    if (!out_dirty || !io_count || dirty_cap == 0u) return;
    out_dirty[0].x = 0;
    out_dirty[0].y = 0;
    out_dirty[0].width = w;
    out_dirty[0].height = h;
    *io_count = 1u;
}

static void crop_rgba_from_monitor(
    const DxgiOutputSlot *slot,
    int32_t rel_x, int32_t rel_y, uint32_t w, uint32_t h,
    uint8_t *out_rgba
) {
    uint64_t src_stride = (uint64_t)slot->mon_w * 4u;
    uint64_t dst_stride = (uint64_t)w * 4u;
    for (uint32_t row = 0; row < h; ++row) {
        uint64_t sy = (uint64_t)(uint32_t)(rel_y + (int32_t)row);
        uint64_t sx = (uint64_t)(uint32_t)rel_x;
        memcpy(out_rgba + (uint64_t)row * dst_stride, slot->last_rgba + sy * src_stride + sx * 4u, (size_t)dst_stride);
    }
}

bool win_dxgi_try_capture_rect(
    int32_t     x,
    int32_t     y,
    uint32_t    width,
    uint32_t    height,
    uint8_t    *out_rgba,
    WinRectRaw *out_dirty,
    uint32_t    dirty_cap,
    uint32_t   *out_dirty_count
) {
    if (out_dirty_count) *out_dirty_count = 0u;
    if (!out_rgba || width == 0u || height == 0u || width > WIN_MAX_DIM || height > WIN_MAX_DIM) return false;

    AcquireSRWLockExclusive(&g_dxgi_lock);

    // Reject spans before even opening a factory. Cache all other failures by
    // output, not crop: moving a window on an unsupported monitor stays cheap.
    POINT point = {x, y};
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONULL);
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    if (!monitor || !GetMonitorInfoW(monitor, &mi) ||
        (int64_t)x + width > mi.rcMonitor.right || (int64_t)y + height > mi.rcMonitor.bottom) {
        ReleaseSRWLockExclusive(&g_dxgi_lock);
        return false;
    }
    static struct { HMONITOR monitor; ULONGLONG until; } blocked[WIN_DXGI_MAX_OUTPUTS];
    uint32_t victim = 0;
    for (uint32_t i = 0; i < WIN_DXGI_MAX_OUTPUTS; ++i) {
        if (blocked[i].monitor == monitor) {
            if (GetTickCount64() < blocked[i].until) {
                ReleaseSRWLockExclusive(&g_dxgi_lock);
                return false;
            }
            victim = i;
            break;
        }
        if (blocked[i].until < blocked[victim].until) victim = i;
    }
    DxgiOutputSlot *slot = dxgi_find_or_init_slot(monitor, &mi.rcMonitor);
    if (!slot) goto unavailable;

    // DXGI metadata is output-local. Subtract the signed desktop origin
    // exactly once here, then subtract only the crop offset from each rect.
    int32_t rel_x = x - slot->desc.DesktopCoordinates.left;
    int32_t rel_y = y - slot->desc.DesktopCoordinates.top;
    bool was_initialized = slot->has_frame;
    DXGI_OUTDUPL_FRAME_INFO info = {0};
    IDXGIResource *res = NULL;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(slot->dupl, was_initialized ? 0u : 50u, &info, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        if (was_initialized) goto cached;
        // Static desktop before first present, not a broken output. GDI serves this poll only.
        ReleaseSRWLockExclusive(&g_dxgi_lock);
        return false;
    }
    if (FAILED(hr) || !res) goto unavailable;
    // A static desktop may never present again. Bootstrap from the first
    // validated surface even if the notification was cursor-only.
    if (was_initialized && info.LastPresentTime.QuadPart == 0) {
        IDXGIResource_Release(res);
        if (FAILED(IDXGIOutputDuplication_ReleaseFrame(slot->dupl))) goto unavailable;
        goto cached;
    }

    uint32_t dirty_count = 0u;
    bool meta_failed = false;
    if (out_dirty && dirty_cap > 0u) {
        if (!was_initialized || info.TotalMetadataBufferSize == 0u) {
            push_full_dirty(width, height, out_dirty, dirty_cap, &dirty_count);
        } else {
            uint8_t *meta = (uint8_t *)malloc((size_t)info.TotalMetadataBufferSize);
            if (!meta) {
                meta_failed = true;
            } else {
                UINT move_bytes = info.TotalMetadataBufferSize;
                HRESULT mhr = IDXGIOutputDuplication_GetFrameMoveRects(slot->dupl, move_bytes, (DXGI_OUTDUPL_MOVE_RECT *)meta, &move_bytes);
                if (SUCCEEDED(mhr)) {
                    UINT n_moves = move_bytes / (UINT)sizeof(DXGI_OUTDUPL_MOVE_RECT);
                    const DXGI_OUTDUPL_MOVE_RECT *moves = (const DXGI_OUTDUPL_MOVE_RECT *)meta;
                    for (UINT i = 0; i < n_moves; ++i) {
                        RECT dest = moves[i].DestinationRect;
                        POINT src = moves[i].SourcePoint;
                        RECT vacated = {src.x, src.y, src.x + (dest.right - dest.left), src.y + (dest.bottom - dest.top)};
                        push_clipped_dirty(&vacated, rel_x, rel_y, width, height, out_dirty, dirty_cap, &dirty_count);
                        push_clipped_dirty(&dest, rel_x, rel_y, width, height, out_dirty, dirty_cap, &dirty_count);
                    }
                } else {
                    meta_failed = true;
                }
                UINT dirty_bytes = info.TotalMetadataBufferSize;
                HRESULT dhr = IDXGIOutputDuplication_GetFrameDirtyRects(slot->dupl, dirty_bytes, (RECT *)meta, &dirty_bytes);
                if (SUCCEEDED(dhr)) {
                    UINT n_dirty = dirty_bytes / (UINT)sizeof(RECT);
                    const RECT *rects = (const RECT *)meta;
                    for (UINT i = 0; i < n_dirty; ++i) {
                        push_clipped_dirty(&rects[i], rel_x, rel_y, width, height, out_dirty, dirty_cap, &dirty_count);
                    }
                } else {
                    meta_failed = true;
                }
                free(meta);
            }
            if (meta_failed || dirty_count >= dirty_cap) {
                push_full_dirty(width, height, out_dirty, dirty_cap, &dirty_count);
            }
        }
    }

    ID3D11Texture2D *tex = NULL;
    hr = IDXGIResource_QueryInterface(res, &IID_ID3D11Texture2D, (void **)&tex);
    IDXGIResource_Release(res);
    if (FAILED(hr) || !tex) {
        (void)IDXGIOutputDuplication_ReleaseFrame(slot->dupl);
        goto unavailable;
    }

    // Verify exact format & dimensions before CopyResource (guards Win11 HDR / ACM / 10-bit / mode change).
    D3D11_TEXTURE2D_DESC src_desc;
    memset(&src_desc, 0, sizeof(src_desc));
    ID3D11Texture2D_GetDesc(tex, &src_desc);
    if (src_desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM ||
        src_desc.Width != slot->mon_w ||
        src_desc.Height != slot->mon_h) {
        ID3D11Texture2D_Release(tex);
        (void)IDXGIOutputDuplication_ReleaseFrame(slot->dupl);
        goto unavailable;
    }

    ID3D11DeviceContext_CopyResource(slot->ctx, (ID3D11Resource *)slot->staging, (ID3D11Resource *)tex);
    ID3D11Texture2D_Release(tex);

    D3D11_MAPPED_SUBRESOURCE mapped;
    memset(&mapped, 0, sizeof(mapped));
    hr = ID3D11DeviceContext_Map(slot->ctx, (ID3D11Resource *)slot->staging, 0u, D3D11_MAP_READ, 0u, &mapped);
    if (FAILED(hr) || !mapped.pData) {
        (void)IDXGIOutputDuplication_ReleaseFrame(slot->dupl);
        goto unavailable;
    }

    uint64_t dst_stride = (uint64_t)slot->mon_w * 4u;
    for (uint32_t row = 0; row < slot->mon_h; ++row) {
        const uint8_t *src = (const uint8_t *)mapped.pData + (uint64_t)row * (uint64_t)mapped.RowPitch;
        uint8_t *dst = slot->last_rgba + (uint64_t)row * dst_stride;
        for (uint32_t col = 0; col < slot->mon_w; ++col) {
            uint64_t off = (uint64_t)col * 4u;
            dst[off + 0u] = src[off + 2u]; // R
            dst[off + 1u] = src[off + 1u]; // G
            dst[off + 2u] = src[off + 0u]; // B
            dst[off + 3u] = 255u;          // A
        }
    }

    ID3D11DeviceContext_Unmap(slot->ctx, (ID3D11Resource *)slot->staging, 0u);
    if (FAILED(IDXGIOutputDuplication_ReleaseFrame(slot->dupl))) goto unavailable;
    slot->has_frame = true;
    if (out_dirty_count) *out_dirty_count = dirty_count;
cached:
    crop_rgba_from_monitor(slot, rel_x, rel_y, width, height, out_rgba);
    ReleaseSRWLockExclusive(&g_dxgi_lock);
    return true;
unavailable:
    dxgi_slot_reset(slot);
    blocked[victim].monitor = monitor;
    blocked[victim].until = GetTickCount64() + 5000;
    ReleaseSRWLockExclusive(&g_dxgi_lock);
    return false;
}
