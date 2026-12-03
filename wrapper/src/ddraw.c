/* IDirectDraw, IDirectDraw2 and IDirectDraw7, palettes and clippers. */
#include "dd.h"
#include <stdlib.h>

DDraw *g_dd;

void dd_unimplemented(const char *name)
{
    log_once("UNIMPLEMENTED %s", name);
}

/* Modes offered to the game: the three it knows (640x480, 800x600, 1024x768), 8-bit palettized or 16-bit RGB565,
   and the one of [display] resolution (patch.c). */
static const struct { int w, h, bpp; } modes[] = {
    { 640, 480, 8 }, { 640, 480, 16 }, { 800, 600, 8 }, { 800, 600, 16 }, { 1024, 768, 8 }, { 1024, 768, 16 },
};

static void set_format(DDPIXELFORMAT *pf, int bpp)
{
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf;
    if (bpp == 8) {
        pf->dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
        pf->dwRGBBitCount = 8;
    } else {
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 16;
        pf->dwRBitMask = 0xF800;
        pf->dwGBitMask = 0x07E0;
        pf->dwBBitMask = 0x001F;
    }
}

/* A DDSURFACEDESC2 whose dwSize says which of the two structures the caller gets (DDSURFACEDESC is its prefix). */
static void mode_desc(DDSURFACEDESC2 *sd, DWORD size, int w, int h, int bpp)
{
    memset(sd, 0, sizeof *sd);
    sd->dwSize = size;
    sd->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    sd->dwWidth = w;
    sd->dwHeight = h;
    sd->lPitch = w * bpp / 8;
    sd->dwRefreshRate = 60;
    set_format(&sd->ddpfPixelFormat, bpp);
}

/* ---- the object behind each interface ---- */

static const void *const dd1_vtbl[23], *const dd2_vtbl[24], *const dd7_vtbl[30];

static DDraw *DD(void *iface)
{
    const void *const *v = ((Iface *)iface)->vtbl;
    return v == dd7_vtbl ? CONTAINER(iface, DDraw, dd7) : v == dd2_vtbl ? CONTAINER(iface, DDraw, dd2) : CONTAINER(iface, DDraw, dd1);
}

static BOOL is_dd7(void *iface) { return ((Iface *)iface)->vtbl == dd7_vtbl; }

static HRESULT WINAPI dd_QueryInterface(void *s, REFIID iid, void **out)
{
    DDraw *dd = DD(s);
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDirectDraw)) *out = &dd->dd1;
    else if (IsEqualGUID(iid, &IID_IDirectDraw2)) *out = &dd->dd2;
    else if (IsEqualGUID(iid, &IID_IDirectDraw7)) *out = &dd->dd7;
    else {
        *out = NULL;
        log_once("DirectDraw::QueryInterface %s: not supported", fmt_guid(iid));
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&dd->ref);
    return S_OK;
}

static ULONG WINAPI dd_AddRef(void *s) { return InterlockedIncrement(&DD(s)->ref); }

static ULONG WINAPI dd_Release(void *s)
{
    DDraw *dd = DD(s);
    LONG r = InterlockedDecrement(&dd->ref);
    if (r == 0) {
        log_debug("DirectDraw %p destroyed", dd);
        if (g_dd == dd) g_dd = NULL;
        free(dd);
    }
    return r;
}

static HRESULT WINAPI dd_Compact(void *s) { return DD_OK; }

static HRESULT WINAPI dd_CreateClipper(void *s, DWORD flags, void **out, IUnknown *outer)
{
    Clipper *c;
    HRESULT hr = clipper_create(&c);
    *out = SUCCEEDED(hr) ? &c->iface : NULL;
    return hr;
}

static HRESULT WINAPI dd_CreatePalette(void *s, DWORD flags, PALETTEENTRY *entries, void **out, IUnknown *outer)
{
    Palette *p;
    HRESULT hr = palette_create(flags, entries, &p);
    *out = SUCCEEDED(hr) ? &p->iface : NULL;
    return hr;
}

static HRESULT WINAPI dd_CreateSurface(void *self, DDSURFACEDESC2 *sd, void **out, IUnknown *outer)
{
    Surface *s;
    HRESULT hr = surface_create(DD(self), sd, &s);
    *out = SUCCEEDED(hr) ? (is_dd7(self) ? (void *)&s->dds7 : (void *)&s->dds) : NULL;
    log_debug("CreateSurface %s => 0x%08lx %p", fmt_sd(sd), (unsigned long)hr, *out);
    return hr;
}

UNIMPL2(dd_DuplicateSurface)

/* the callback gets a DDSURFACEDESC from IDirectDraw/2, a DDSURFACEDESC2 from IDirectDraw7 */
static HRESULT WINAPI dd_EnumDisplayModes(void *s, DWORD flags, DDSURFACEDESC2 *filter, void *ctx, LPDDENUMMODESCALLBACK2 cb)
{
    for (int i = 0; i < ARRAYSIZE(modes) + 1; i++) {
        DDSURFACEDESC2 sd;
        if (i == ARRAYSIZE(modes) && g_wide_w == 1024 && g_wide_h == 768) break;
        int w = i < ARRAYSIZE(modes) ? modes[i].w : g_wide_w, h = i < ARRAYSIZE(modes) ? modes[i].h : g_wide_h;
        mode_desc(&sd, is_dd7(s) ? sizeof(DDSURFACEDESC2) : sizeof(DDSURFACEDESC), w, h, i < ARRAYSIZE(modes) ? modes[i].bpp : 16);
        if (filter && (filter->dwFlags & DDSD_WIDTH) && filter->dwWidth != sd.dwWidth) continue;
        if (filter && (filter->dwFlags & DDSD_HEIGHT) && filter->dwHeight != sd.dwHeight) continue;
        if (filter && (filter->dwFlags & DDSD_PIXELFORMAT) &&
            filter->ddpfPixelFormat.dwRGBBitCount != sd.ddpfPixelFormat.dwRGBBitCount) continue;
        if (cb(&sd, ctx) == DDENUMRET_CANCEL) break;
    }
    return DD_OK;
}

UNIMPL4(dd_EnumSurfaces)
static HRESULT WINAPI dd_FlipToGDISurface(void *s) { return DD_OK; }

static HRESULT WINAPI dd_GetCaps(void *s, DDCAPS *drv, DDCAPS *hel)
{
    DDCAPS c;
    memset(&c, 0, sizeof c);
    c.dwSize = sizeof c;
    c.dwCaps = DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY | DDCAPS_CANBLTSYSMEM |
               DDCAPS_CANCLIP | DDCAPS_CANCLIPSTRETCHED | DDCAPS_PALETTE;
    c.dwCaps2 = DDCAPS2_NOPAGELOCKREQUIRED | DDCAPS2_WIDESURFACES;
    c.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
    c.dwPalCaps = DDPCAPS_8BIT | DDPCAPS_ALLOW256;
    c.dwVidMemTotal = c.dwVidMemFree = 64 << 20;
    c.ddsCaps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER | DDSCAPS_OFFSCREENPLAIN |
                       DDSCAPS_PALETTE | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY |
                       DDSCAPS_LOCALVIDMEM;
    for (int i = 0; i < 2; i++) {
        DDCAPS *d = i ? hel : drv;
        if (!d) continue;
        DWORD size = d->dwSize && d->dwSize < sizeof c ? d->dwSize : sizeof c;
        memcpy(d, &c, size);
        d->dwSize = size;
    }
    return DD_OK;
}

static HRESULT WINAPI dd_GetDisplayMode(void *s, DDSURFACEDESC2 *sd)
{
    DDraw *dd = DD(s);
    DWORD size = sd->dwSize ? sd->dwSize : is_dd7(s) ? sizeof(DDSURFACEDESC2) : sizeof(DDSURFACEDESC);
    DDSURFACEDESC2 m;
    mode_desc(&m, size, dd->width ? dd->width : 640, dd->height ? dd->height : 480, dd->bpp ? dd->bpp : 16);
    memcpy(sd, &m, min(size, sizeof m));
    return DD_OK;
}

static HRESULT WINAPI dd_GetFourCCCodes(void *s, DWORD *n, DWORD *codes) { if (n) *n = 0; return DD_OK; }

static HRESULT WINAPI dd_GetGDISurface(void *self, void **o)
{
    DDraw *dd = DD(self);
    if (!dd->primary) { *o = NULL; return DDERR_NOTFOUND; }
    surface_addref(dd->primary);
    *o = is_dd7(self) ? (void *)&dd->primary->dds7 : (void *)&dd->primary->dds;
    return DD_OK;
}

static HRESULT WINAPI dd_GetMonitorFrequency(void *s, DWORD *f) { *f = 60; return DD_OK; }
static HRESULT WINAPI dd_GetScanLine(void *s, DWORD *l) { *l = 0; return DD_OK; }
static HRESULT WINAPI dd_GetVerticalBlankStatus(void *s, BOOL *b) { *b = TRUE; return DD_OK; }
static HRESULT WINAPI dd_Initialize(void *s, GUID *g) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI dd_RestoreDisplayMode(void *s) { return DD_OK; }

static HRESULT WINAPI dd_SetCooperativeLevel(void *s, HWND hwnd, DWORD flags)
{
    DDraw *dd = DD(s);
    log_debug("SetCooperativeLevel hwnd %p flags 0x%lx", hwnd, flags);
    if (hwnd) dd->hwnd = hwnd;
    return DD_OK;
}

static HRESULT set_mode(DDraw *dd, DWORD w, DWORD h, DWORD bpp)
{
    log_line("SetDisplayMode %lux%lux%lu", w, h, bpp);
    if (bpp != 8 && bpp != 16) return DDERR_INVALIDMODE;
    dd->width = w;
    dd->height = h;
    dd->bpp = bpp;
    present_set_mode(dd->hwnd, w, h);
    return DD_OK;
}

static HRESULT WINAPI dd1_SetDisplayMode(void *s, DWORD w, DWORD h, DWORD bpp) { return set_mode(DD(s), w, h, bpp); }
static HRESULT WINAPI dd2_SetDisplayMode(void *s, DWORD w, DWORD h, DWORD bpp, DWORD refresh, DWORD flags) { return set_mode(DD(s), w, h, bpp); }
static HRESULT WINAPI dd_WaitForVerticalBlank(void *s, DWORD f, HANDLE e) { return DD_OK; }

static HRESULT WINAPI dd_GetAvailableVidMem(void *s, void *caps, DWORD *total, DWORD *free_)
{
    if (total) *total = 64 << 20;
    if (free_) *free_ = 48 << 20;
    return DD_OK;
}

UNIMPL2(dd_GetSurfaceFromDC)
static HRESULT WINAPI dd_RestoreAllSurfaces(void *s) { return DD_OK; }
static HRESULT WINAPI dd_TestCooperativeLevel(void *s) { return DD_OK; }

static HRESULT WINAPI dd_GetDeviceIdentifier(void *s, DDDEVICEIDENTIFIER2 *id, DWORD flags)
{
    memset(id, 0, sizeof *id);
    lstrcpyA(id->szDriver, "display");
    lstrcpyA(id->szDescription, "Le terre dell'oro Revived DirectDraw");
    return DD_OK;
}

UNIMPL2(dd_StartModeTest)
UNIMPL2(dd_EvaluateMode)

static const void *const dd1_vtbl[23] = {
    dd_QueryInterface, dd_AddRef, dd_Release, dd_Compact, dd_CreateClipper, dd_CreatePalette, dd_CreateSurface,
    dd_DuplicateSurface, dd_EnumDisplayModes, dd_EnumSurfaces, dd_FlipToGDISurface, dd_GetCaps, dd_GetDisplayMode,
    dd_GetFourCCCodes, dd_GetGDISurface, dd_GetMonitorFrequency, dd_GetScanLine, dd_GetVerticalBlankStatus,
    dd_Initialize, dd_RestoreDisplayMode, dd_SetCooperativeLevel, dd1_SetDisplayMode, dd_WaitForVerticalBlank,
};

static const void *const dd2_vtbl[24] = {
    dd_QueryInterface, dd_AddRef, dd_Release, dd_Compact, dd_CreateClipper, dd_CreatePalette, dd_CreateSurface,
    dd_DuplicateSurface, dd_EnumDisplayModes, dd_EnumSurfaces, dd_FlipToGDISurface, dd_GetCaps, dd_GetDisplayMode,
    dd_GetFourCCCodes, dd_GetGDISurface, dd_GetMonitorFrequency, dd_GetScanLine, dd_GetVerticalBlankStatus,
    dd_Initialize, dd_RestoreDisplayMode, dd_SetCooperativeLevel, dd2_SetDisplayMode, dd_WaitForVerticalBlank,
    dd_GetAvailableVidMem,
};

static const void *const dd7_vtbl[30] = {
    dd_QueryInterface, dd_AddRef, dd_Release, dd_Compact, dd_CreateClipper, dd_CreatePalette, dd_CreateSurface,
    dd_DuplicateSurface, dd_EnumDisplayModes, dd_EnumSurfaces, dd_FlipToGDISurface, dd_GetCaps, dd_GetDisplayMode,
    dd_GetFourCCCodes, dd_GetGDISurface, dd_GetMonitorFrequency, dd_GetScanLine, dd_GetVerticalBlankStatus,
    dd_Initialize, dd_RestoreDisplayMode, dd_SetCooperativeLevel, dd2_SetDisplayMode, dd_WaitForVerticalBlank,
    dd_GetAvailableVidMem, dd_GetSurfaceFromDC, dd_RestoreAllSurfaces, dd_TestCooperativeLevel,
    dd_GetDeviceIdentifier, dd_StartModeTest, dd_EvaluateMode,
};

HRESULT ddraw_create(DDraw **out)
{
    DDraw *dd = calloc(1, sizeof *dd);
    if (!dd) return DDERR_OUTOFMEMORY;
    dd->dd1.vtbl = dd1_vtbl;
    dd->dd2.vtbl = dd2_vtbl;
    dd->dd7.vtbl = dd7_vtbl;
    dd->ref = 1;
    g_dd = dd;
    *out = dd;
    return DD_OK;
}

/* ---- palettes ---- */

#define PAL(p) CONTAINER(p, Palette, iface)

static HRESULT WINAPI pal_QueryInterface(void *s, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDirectDrawPalette)) {
        InterlockedIncrement(&PAL(s)->ref);
        *out = s;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI pal_AddRef(void *s) { return InterlockedIncrement(&PAL(s)->ref); }
void palette_release(Palette *p)
{
    if (!InterlockedDecrement(&p->ref)) free(p);
}
static ULONG WINAPI pal_Release(void *s)
{
    LONG r = PAL(s)->ref - 1;
    palette_release(PAL(s));
    return r;
}
static HRESULT WINAPI pal_GetCaps(void *s, DWORD *caps) { *caps = DDPCAPS_8BIT | DDPCAPS_ALLOW256; return DD_OK; }
static HRESULT WINAPI pal_GetEntries(void *s, DWORD flags, DWORD first, DWORD count, PALETTEENTRY *e)
{
    if (first + count > 256) return DDERR_INVALIDPARAMS;
    memcpy(e, PAL(s)->entries + first, count * sizeof *e);
    return DD_OK;
}
static HRESULT WINAPI pal_Initialize(void *s, void *dd, DWORD f, PALETTEENTRY *e) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI pal_SetEntries(void *s, DWORD flags, DWORD first, DWORD count, PALETTEENTRY *e)
{
    if (first + count > 256) return DDERR_INVALIDPARAMS;
    memcpy(PAL(s)->entries + first, e, count * sizeof *e);
    /* palette fades change the picture without touching the pixels */
    if (g_dd && g_dd->primary && g_dd->primary->pal == PAL(s)) present_frame(g_dd->primary, NULL);
    return DD_OK;
}

static const void *const pal_vtbl[] = {
    pal_QueryInterface, pal_AddRef, pal_Release, pal_GetCaps, pal_GetEntries, pal_Initialize, pal_SetEntries,
};

Palette *palette_from(void *iface)
{
    return iface && ((Iface *)iface)->vtbl == pal_vtbl ? PAL(iface) : NULL;
}

HRESULT palette_create(DWORD flags, const PALETTEENTRY *entries, Palette **out)
{
    Palette *p = calloc(1, sizeof *p);
    if (!p) return DDERR_OUTOFMEMORY;
    p->iface.vtbl = pal_vtbl;
    p->ref = 1;
    if (entries) memcpy(p->entries, entries, (flags & DDPCAPS_8BIT ? 256 : 16) * sizeof *entries);
    *out = p;
    return DD_OK;
}

/* ---- clippers: only remember the window ---- */

#define CLIP(p) CONTAINER(p, Clipper, iface)

static HRESULT WINAPI clip_QueryInterface(void *s, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDirectDrawClipper)) {
        InterlockedIncrement(&CLIP(s)->ref);
        *out = s;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI clip_AddRef(void *s) { return InterlockedIncrement(&CLIP(s)->ref); }
void clipper_release(Clipper *c)
{
    if (!InterlockedDecrement(&c->ref)) free(c);
}
static ULONG WINAPI clip_Release(void *s)
{
    LONG r = CLIP(s)->ref - 1;
    clipper_release(CLIP(s));
    return r;
}
/* The whole virtual screen is visible: one rectangle (screen coordinates are virtual ones for the game). */
static HRESULT WINAPI clip_GetClipList(void *s, RECT *clip, RGNDATA *rd, DWORD *size)
{
    RECT r = { 0, 0, g_dd && g_dd->width ? g_dd->width : 640, g_dd && g_dd->height ? g_dd->height : 480 };
    if (clip && !IntersectRect(&r, &r, clip)) SetRectEmpty(&r);
    DWORD need = sizeof(RGNDATAHEADER) + sizeof(RECT);
    if (!size) return DDERR_INVALIDPARAMS;
    if (!rd) {
        *size = need;
        return DD_OK;
    }
    if (*size < need) {
        *size = need;
        return DDERR_REGIONTOOSMALL;
    }
    rd->rdh = (RGNDATAHEADER){ sizeof(RGNDATAHEADER), RDH_RECTANGLES, IsRectEmpty(&r) ? 0 : 1, sizeof(RECT), r };
    memcpy(rd->Buffer, &r, sizeof r);
    return DD_OK;
}
static HRESULT WINAPI clip_GetHWnd(void *s, HWND *h) { *h = CLIP(s)->hwnd; return DD_OK; }
static HRESULT WINAPI clip_Initialize(void *s, void *dd, DWORD f) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI clip_IsClipListChanged(void *s, BOOL *b) { *b = FALSE; return DD_OK; }
static HRESULT WINAPI clip_SetClipList(void *s, RGNDATA *r, DWORD f) { return DD_OK; }
static HRESULT WINAPI clip_SetHWnd(void *s, DWORD f, HWND h) { CLIP(s)->hwnd = h; return DD_OK; }

static const void *const clip_vtbl[] = {
    clip_QueryInterface, clip_AddRef, clip_Release, clip_GetClipList, clip_GetHWnd, clip_Initialize,
    clip_IsClipListChanged, clip_SetClipList, clip_SetHWnd,
};

HRESULT clipper_create(Clipper **out)
{
    Clipper *c = calloc(1, sizeof *c);
    if (!c) return DDERR_OUTOFMEMORY;
    c->iface.vtbl = clip_vtbl;
    c->ref = 1;
    *out = c;
    return DD_OK;
}

/* ---- logging ---- */

const char *fmt_sd(const DDSURFACEDESC2 *sd)
{
    if (!sd) return "NULL";
    return fmt("{flags 0x%lx caps 0x%lx %lux%lu backbuffers %lu pf flags 0x%lx bits %lu masks %lx/%lx/%lx}", sd->dwFlags,
               sd->ddsCaps.dwCaps, sd->dwWidth, sd->dwHeight, sd->dwBackBufferCount, sd->ddpfPixelFormat.dwFlags,
               sd->ddpfPixelFormat.dwRGBBitCount, sd->ddpfPixelFormat.dwRBitMask, sd->ddpfPixelFormat.dwGBitMask,
               sd->ddpfPixelFormat.dwBBitMask);
}
