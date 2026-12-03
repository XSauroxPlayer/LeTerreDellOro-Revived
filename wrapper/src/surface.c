/* IDirectDrawSurface (1, 2, 3) and IDirectDrawSurface7 in system memory, one object behind both interfaces.
   Changes to the primary surface are shown by present.c. */
#include "dd.h"
#include <stdlib.h>

static const void *const surf_vtbl[40], *const surf7_vtbl[49];

static BOOL is7(void *iface) { return ((Iface *)iface)->vtbl == surf7_vtbl; }
static Surface *SURF(void *iface) { return is7(iface) ? CONTAINER(iface, Surface, dds7) : CONTAINER(iface, Surface, dds); }
/* the interface of s of the same version as `like` */
static void *iface_like(Surface *s, void *like) { return is7(like) ? (void *)&s->dds7 : (void *)&s->dds; }

/* ---- memory ---- */

static BOOL buffer_alloc(Surface *s)
{
    struct { BITMAPINFOHEADER h; DWORD masks_or_colors[256]; } bi;
    memset(&bi, 0, sizeof bi);
    bi.h.biSize = sizeof bi.h;
    bi.h.biWidth = s->w;
    bi.h.biHeight = -s->h;
    bi.h.biPlanes = 1;
    bi.h.biBitCount = (WORD)s->bpp;
    if (s->bpp == 16) {
        bi.h.biCompression = BI_BITFIELDS;
        bi.masks_or_colors[0] = s->pf.dwRBitMask;
        bi.masks_or_colors[1] = s->pf.dwGBitMask;
        bi.masks_or_colors[2] = s->pf.dwBBitMask;
    } else if (s->bpp == 8) {
        for (int i = 0; i < 256; i++) bi.masks_or_colors[i] = i * 0x010101;
        bi.h.biClrUsed = 256;
    }
    void *bits = NULL;
    s->buf.dib = CreateDIBSection(NULL, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!s->buf.dib) {
        log_line("CreateDIBSection %dx%dx%d failed (%lu): using plain memory", s->w, s->h, s->bpp, GetLastError());
        bits = calloc(s->pitch, s->h);
    }
    s->buf.bits = bits;
    return bits != NULL;
}

static void buffer_free(Buffer *b)
{
    if (b->dc) {
        SelectObject(b->dc, b->old_bmp);
        DeleteDC(b->dc);
    }
    if (b->dib) DeleteObject(b->dib);
    else free(b->bits);
    memset(b, 0, sizeof *b);
}

static BYTE *pixel_ptr(Surface *s, int x, int y) { return s->buf.bits + y * s->pitch + x * (s->bpp / 8); }

/* ---- creation and lifetime ---- */

Surface *surface_from(void *iface)
{
    if (!iface) return NULL;
    const void *const *v = ((Iface *)iface)->vtbl;
    return v == surf_vtbl || v == surf7_vtbl ? SURF(iface) : NULL;
}

static void default_format(DDPIXELFORMAT *pf, int bpp)
{
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf;
    pf->dwFlags = DDPF_RGB | (bpp == 8 ? DDPF_PALETTEINDEXED8 : 0);
    pf->dwRGBBitCount = bpp;
    if (bpp == 16) {
        pf->dwRBitMask = 0xF800;
        pf->dwGBitMask = 0x07E0;
        pf->dwBBitMask = 0x001F;
    }
}

static Surface *surface_new(DDraw *dd, int w, int h, DWORD caps, const DDPIXELFORMAT *pf)
{
    Surface *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->dds.vtbl = surf_vtbl;
    s->dds7.vtbl = surf7_vtbl;
    s->ref = 1;
    s->dd = dd;
    s->w = w;
    s->h = h;
    s->caps = caps;
    if (pf) s->pf = *pf;
    else default_format(&s->pf, dd->bpp ? dd->bpp : 16);
    s->bpp = (s->pf.dwFlags & DDPF_PALETTEINDEXED8) ? 8 : (int)s->pf.dwRGBBitCount;
    s->pitch = ((s->w * s->bpp / 8) + 3) & ~3;
    if (!buffer_alloc(s)) {
        free(s);
        return NULL;
    }
    return s;
}

HRESULT surface_create(DDraw *dd, const DDSURFACEDESC2 *sd, Surface **out)
{
    DWORD caps = (sd->dwFlags & DDSD_CAPS) ? sd->ddsCaps.dwCaps : 0;
    const DDPIXELFORMAT *pf = (sd->dwFlags & DDSD_PIXELFORMAT) ? &sd->ddpfPixelFormat : NULL;
    int w = (sd->dwFlags & DDSD_WIDTH) ? (int)sd->dwWidth : 0;
    int h = (sd->dwFlags & DDSD_HEIGHT) ? (int)sd->dwHeight : 0;
    if (!(caps & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY))) caps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;

    if (caps & DDSCAPS_PRIMARYSURFACE) {
        w = dd->width ? dd->width : 640;
        h = dd->height ? dd->height : 480;
        Surface *p = surface_new(dd, w, h, caps | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE, NULL);
        if (!p) return DDERR_OUTOFMEMORY;
        if ((sd->dwFlags & DDSD_BACKBUFFERCOUNT) && sd->dwBackBufferCount) {
            if (sd->dwBackBufferCount > 1) log_once("%lu back buffers requested: using 1", sd->dwBackBufferCount);
            DWORD bcaps = (caps & ~(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE)) | DDSCAPS_BACKBUFFER;
            p->back = surface_new(dd, w, h, bcaps, NULL);
            if (!p->back) {
                surface_release(p);
                return DDERR_OUTOFMEMORY;
            }
            p->back->chain_owner = p;
        }
        dd->primary = p;
        *out = p;
        return DD_OK;
    }
    if (w <= 0 || h <= 0) return DDERR_INVALIDPARAMS;
    if (pf && !(pf->dwFlags & DDPF_RGB)) {
        log_line("unsupported pixel format flags 0x%lx", pf->dwFlags);
        return DDERR_INVALIDPIXELFORMAT;
    }
    if (pf && pf->dwRGBBitCount != 8 && pf->dwRGBBitCount != 16 && pf->dwRGBBitCount != 32) {
        log_line("unsupported %lu-bit pixel format", pf->dwRGBBitCount);
        return DDERR_INVALIDPIXELFORMAT;
    }
    *out = surface_new(dd, w, h, caps, pf);
    return *out ? DD_OK : DDERR_OUTOFMEMORY;
}

void surface_addref(Surface *s) { InterlockedIncrement(&s->ref); }

void surface_release(Surface *s)
{
    if (InterlockedDecrement(&s->ref)) return;
    present_forget(s);
    if (s->back) surface_release(s->back);
    if (s->pal) palette_release(s->pal);
    if (s->clipper) clipper_release(s->clipper);
    if (s->dd && s->dd->primary == s) s->dd->primary = NULL;
    buffer_free(&s->buf);
    free(s);
}

/* ---- descriptions ---- */

/* sd is a DDSURFACEDESC or a DDSURFACEDESC2 (as its dwSize says, else as the interface `like` says) */
static void fill_desc(Surface *s, DDSURFACEDESC2 *sd, void *like)
{
    DWORD size = sd->dwSize == sizeof(DDSURFACEDESC) || sd->dwSize == sizeof(DDSURFACEDESC2) ? sd->dwSize
                 : is7(like) ? sizeof(DDSURFACEDESC2) : sizeof(DDSURFACEDESC);
    memset(sd, 0, size);
    sd->dwSize = size;
    sd->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    sd->dwWidth = s->w;
    sd->dwHeight = s->h;
    sd->lPitch = s->pitch;
    sd->ddpfPixelFormat = s->pf;
    sd->ddsCaps.dwCaps = s->caps;
    if (s->back) {
        sd->dwFlags |= DDSD_BACKBUFFERCOUNT;
        sd->dwBackBufferCount = 1;
    }
    if (s->ck_flags & DDCKEY_SRCBLT) {
        sd->dwFlags |= DDSD_CKSRCBLT;
        sd->ddckCKSrcBlt = s->ck_src;
    }
    if (s->ck_flags & DDCKEY_DESTBLT) {
        sd->dwFlags |= DDSD_CKDESTBLT;
        sd->ddckCKDestBlt = s->ck_dst;
    }
}

static BOOL is_front(Surface *s) { return s->dd && s->dd->primary == s; }

/* ---- blits ---- */

static BOOL clip_rect(RECT *r, int w, int h)
{
    if (r->left < 0) r->left = 0;
    if (r->top < 0) r->top = 0;
    if (r->right > w) r->right = w;
    if (r->bottom > h) r->bottom = h;
    return r->left < r->right && r->top < r->bottom;
}

static DWORD read_px(const BYTE *p, int bpp) { return bpp == 2 ? *(const WORD *)p : bpp == 4 ? *(const DWORD *)p : *p; }
static void write_px(BYTE *p, int bpp, DWORD v)
{
    if (bpp == 2) *(WORD *)p = (WORD)v;
    else if (bpp == 4) *(DWORD *)p = v;
    else *p = (BYTE)v;
}

static void fill(Surface *s, RECT r, DWORD color)
{
    if (!clip_rect(&r, s->w, s->h)) return;
    int bpp = s->bpp / 8;
    for (int y = r.top; y < r.bottom; y++) {
        BYTE *p = pixel_ptr(s, r.left, y);
        if (bpp == 1) memset(p, (BYTE)color, r.right - r.left);
        else for (int x = r.left; x < r.right; x++, p += bpp) write_px(p, bpp, color);
    }
}

/* Copies the src rect to the dst rect (stretching with nearest sampling); with a source key, skips source pixels
   in [src_lo, src_hi]; with a destination key, writes only where the destination is in [dst_lo, dst_hi].
   Both surfaces have the same depth. Overlapping copies within one surface go through a temporary copy. */
typedef struct { BOOL src_key, dst_key; DWORD src_lo, src_hi, dst_lo, dst_hi; } Keys;

static void copy(Surface *dst, RECT dr, Surface *src, RECT sr, const Keys *k)
{
    int dw = dr.right - dr.left, dh = dr.bottom - dr.top, sw = sr.right - sr.left, sh = sr.bottom - sr.top;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    if (sr.left < 0 || sr.top < 0 || sr.right > src->w || sr.bottom > src->h) {
        /* A source rect past the source's edges (DirectDraw: DDERR_INVALIDRECT). The game makes one when a
           location narrower than the view is centred (patch.c): the ground is copied from the camera position,
           which is then negative. The part inside the source is copied, the rest of the destination is black. */
        if (dw != sw || dh != sh) return;
        RECT in = sr;
        if (!clip_rect(&in, src->w, src->h)) {
            fill(dst, dr, 0);
            return;
        }
        RECT out = { dr.left + in.left - sr.left, dr.top + in.top - sr.top, 0, 0 };
        out.right = out.left + in.right - in.left;
        out.bottom = out.top + in.bottom - in.top;
        if (!k->src_key && !k->dst_key) {   /* the black: around the copied part */
            fill(dst, (RECT){ dr.left, dr.top, dr.right, out.top }, 0);
            fill(dst, (RECT){ dr.left, out.bottom, dr.right, dr.bottom }, 0);
            fill(dst, (RECT){ dr.left, out.top, out.left, out.bottom }, 0);
            fill(dst, (RECT){ out.right, out.top, dr.right, out.bottom }, 0);
        }
        log_once("Blt with a source rect past the source's edges: the part inside is copied");
        copy(dst, out, src, in, k);
        return;
    }
    int bpp = dst->bpp / 8;
    BOOL same_size = dw == sw && dh == sh;
    BYTE *tmp = NULL;
    if (dst == src) {
        tmp = malloc((size_t)sw * sh * bpp);
        if (!tmp) return;
        for (int y = 0; y < sh; y++) memcpy(tmp + (size_t)y * sw * bpp, pixel_ptr(src, sr.left, sr.top + y), sw * bpp);
    }
    BOOL plain = same_size && !k->src_key && !k->dst_key;
    for (int y = 0; y < dh; y++) {
        int dy = dr.top + y;
        if (dy < 0 || dy >= dst->h) continue;
        int sy = same_size ? y : (int)((long long)y * sh / dh);
        const BYTE *srow = tmp ? tmp + (size_t)sy * sw * bpp : pixel_ptr(src, sr.left, sr.top + sy);
        BYTE *drow = pixel_ptr(dst, 0, dy);
        if (plain && dr.left >= 0 && dr.right <= dst->w) {
            memcpy(drow + dr.left * bpp, srow, dw * bpp);
            continue;
        }
        for (int x = 0; x < dw; x++) {
            int dx = dr.left + x;
            if (dx < 0 || dx >= dst->w) continue;
            int sx = same_size ? x : (int)((long long)x * sw / dw);
            DWORD v = read_px(srow + sx * bpp, bpp);
            if (k->src_key && v >= k->src_lo && v <= k->src_hi) continue;
            if (k->dst_key) {
                DWORD d = read_px(drow + dx * bpp, bpp);
                if (d < k->dst_lo || d > k->dst_hi) continue;
            }
            write_px(drow + dx * bpp, bpp, v);
        }
    }
    free(tmp);
}

volatile LONG g_stat_blts, g_stat_locks, g_stat_dcs, g_stat_flips;
volatile LONGLONG g_stat_blt_px, g_stat_ticks;

LONGLONG qpc(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

static HRESULT blt(Surface *dst, RECT *dst_rect, Surface *src, RECT *src_rect, DWORD flags, DDBLTFX *fx);

static HRESULT do_blt(Surface *dst, RECT *dst_rect, Surface *src, RECT *src_rect, DWORD flags, DDBLTFX *fx)
{
    LONGLONG t0 = qpc();
    RECT r = { 0, 0, dst->w, dst->h };
    if (dst_rect) r = *dst_rect;
    HRESULT hr = blt(dst, dst_rect, src, src_rect, flags, fx);
    g_stat_blts++;
    g_stat_blt_px += (LONGLONG)(r.right - r.left) * (r.bottom - r.top);
    g_stat_ticks += qpc() - t0;
    return hr;
}

static HRESULT blt(Surface *dst, RECT *dst_rect, Surface *src, RECT *src_rect, DWORD flags, DDBLTFX *fx)
{
    RECT dr = { 0, 0, dst->w, dst->h };
    if (dst_rect) dr = *dst_rect;
    if (flags & DDBLT_COLORFILL) {
        fill(dst, dr, fx ? fx->dwFillColor : 0);
    } else if (src) {
        RECT sr = { 0, 0, src->w, src->h };
        if (src_rect) sr = *src_rect;
        if (src->bpp != dst->bpp) {
            log_once("Blt between %d and %d bit surfaces not supported", src->bpp, dst->bpp);
            return DDERR_UNSUPPORTED;
        }
        if (flags & DDBLT_DDFX) log_once("Blt with DDFX 0x%lx not supported: plain copy", fx ? fx->dwDDFX : 0);
        Keys k = { 0 };
        if ((flags & DDBLT_KEYSRCOVERRIDE) && fx) {
            k.src_key = TRUE;
            k.src_lo = fx->ddckSrcColorkey.dwColorSpaceLowValue;
            k.src_hi = fx->ddckSrcColorkey.dwColorSpaceHighValue;
        } else if ((flags & DDBLT_KEYSRC) && (src->ck_flags & DDCKEY_SRCBLT)) {
            k.src_key = TRUE;
            k.src_lo = src->ck_src.dwColorSpaceLowValue;
            k.src_hi = src->ck_src.dwColorSpaceHighValue;
        }
        if ((flags & DDBLT_KEYDESTOVERRIDE) && fx) {
            k.dst_key = TRUE;
            k.dst_lo = fx->ddckDestColorkey.dwColorSpaceLowValue;
            k.dst_hi = fx->ddckDestColorkey.dwColorSpaceHighValue;
        } else if ((flags & DDBLT_KEYDEST) && (dst->ck_flags & DDCKEY_DESTBLT)) {
            k.dst_key = TRUE;
            k.dst_lo = dst->ck_dst.dwColorSpaceLowValue;
            k.dst_hi = dst->ck_dst.dwColorSpaceHighValue;
        }
        if (k.src_hi < k.src_lo) k.src_hi = k.src_lo;
        if (k.dst_hi < k.dst_lo) k.dst_hi = k.dst_lo;
        copy(dst, dr, src, sr, &k);
    } else {
        log_once("Blt flags 0x%lx without source not supported", flags);
        return DDERR_UNSUPPORTED;
    }
    if (is_front(dst)) present_frame(dst, &dr);
    return DD_OK;
}

/* ---- IDirectDrawSurface3 ---- */

static HRESULT WINAPI s_QueryInterface(void *self, REFIID iid, void **out)
{
    Surface *s = SURF(self);
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDirectDrawSurface) ||
        IsEqualGUID(iid, &IID_IDirectDrawSurface2) || IsEqualGUID(iid, &IID_IDirectDrawSurface3)) {
        surface_addref(s);
        *out = &s->dds;
        return S_OK;
    }
    if (IsEqualGUID(iid, &IID_IDirectDrawSurface7)) {
        surface_addref(s);
        *out = &s->dds7;
        return S_OK;
    }
    *out = NULL;
    log_once("Surface::QueryInterface %s: not supported", fmt_guid(iid));
    return E_NOINTERFACE;
}
static ULONG WINAPI s_AddRef(void *self) { return InterlockedIncrement(&SURF(self)->ref); }
static ULONG WINAPI s_Release(void *self)
{
    Surface *s = SURF(self);
    LONG r = s->ref - 1;
    surface_release(s);
    return r;
}
UNIMPL1(s_AddAttachedSurface)
UNIMPL1(s_AddOverlayDirtyRect)
static HRESULT WINAPI s_Blt(void *self, RECT *dr, void *src, RECT *sr, DWORD flags, DDBLTFX *fx)
{
    return do_blt(SURF(self), dr, surface_from(src), sr, flags, fx);
}
UNIMPL3(s_BltBatch)
static HRESULT WINAPI s_BltFast(void *self, DWORD x, DWORD y, void *src_iface, RECT *sr, DWORD trans)
{
    Surface *s = SURF(self), *src = surface_from(src_iface);
    if (!src) return DDERR_INVALIDPARAMS;
    RECT r = { 0, 0, src->w, src->h };
    if (sr) r = *sr;
    RECT dr = { (LONG)x, (LONG)y, (LONG)x + r.right - r.left, (LONG)y + r.bottom - r.top };
    DWORD flags = (trans & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0;
    if (trans & DDBLTFAST_DESTCOLORKEY) flags |= DDBLT_KEYDEST;
    return do_blt(s, &dr, src, &r, flags, NULL);
}
UNIMPL2(s_DeleteAttachedSurface)
static HRESULT WINAPI s_EnumAttachedSurfaces(void *self, void *ctx, LPDDENUMSURFACESCALLBACK7 cb)
{
    Surface *s = SURF(self);
    if (s->back) {
        DDSURFACEDESC2 sd = { 0 };
        fill_desc(s->back, &sd, self);
        surface_addref(s->back);
        cb(iface_like(s->back, self), &sd, ctx);
    }
    return DD_OK;
}
UNIMPL3(s_EnumOverlayZOrders)

/* Flip waits for the next 60 Hz tick, as a flip on a 60 Hz display mode would. */
static void pace_frames(void)
{
    static LARGE_INTEGER freq, last;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    LONGLONG frame = freq.QuadPart / 60;
    if (last.QuadPart && now.QuadPart - last.QuadPart < frame) {
        LONGLONG wait_ms = (frame - (now.QuadPart - last.QuadPart)) * 1000 / freq.QuadPart;
        if (wait_ms > 1) Sleep((DWORD)wait_ms - 1);
        do QueryPerformanceCounter(&now); while (now.QuadPart - last.QuadPart < frame);
    }
    last = now;
}

static HRESULT WINAPI s_Flip(void *self, void *override, DWORD flags)
{
    Surface *s = SURF(self);
    if (!s->back) return DDERR_NOTFLIPPABLE;
    Buffer t = s->buf;
    s->buf = s->back->buf;
    s->back->buf = t;
    g_stat_flips++;
    present_frame(s, NULL);
    if (!(flags & DDFLIP_NOVSYNC)) pace_frames();
    return DD_OK;
}
static HRESULT WINAPI s_GetAttachedSurface(void *self, DDSCAPS *caps, void **out)
{
    Surface *s = SURF(self);
    if (!s->back || !(caps->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP))) {
        *out = NULL;
        return DDERR_NOTFOUND;
    }
    surface_addref(s->back);
    *out = iface_like(s->back, self);
    return DD_OK;
}
static HRESULT WINAPI s_GetBltStatus(void *self, DWORD f) { return DD_OK; }
static HRESULT WINAPI s_GetCaps(void *self, DDSCAPS2 *caps)
{
    if (is7(self)) memset(caps, 0, sizeof *caps); /* DDSCAPS2 for IDirectDrawSurface7, DDSCAPS before */
    caps->dwCaps = SURF(self)->caps;
    return DD_OK;
}
static HRESULT WINAPI s_GetClipper(void *self, void **out)
{
    Surface *s = SURF(self);
    if (!s->clipper) { *out = NULL; return DDERR_NOCLIPPERATTACHED; }
    InterlockedIncrement(&s->clipper->ref);
    *out = &s->clipper->iface;
    return DD_OK;
}
static HRESULT WINAPI s_GetColorKey(void *self, DWORD flags, DDCOLORKEY *ck)
{
    Surface *s = SURF(self);
    if (!(s->ck_flags & flags)) return DDERR_NOCOLORKEY;
    *ck = (flags & DDCKEY_SRCBLT) ? s->ck_src : s->ck_dst;
    return DD_OK;
}
static HRESULT WINAPI s_GetDC(void *self, HDC *dc)
{
    Surface *s = SURF(self);
    if (!s->buf.dib) return DDERR_CANTCREATEDC;
    g_stat_dcs++;
    if (!s->buf.dc) {
        s->buf.dc = CreateCompatibleDC(NULL);
        s->buf.old_bmp = SelectObject(s->buf.dc, s->buf.dib);
    }
    Palette *pal = s->pal ? s->pal : s->dd && s->dd->primary ? s->dd->primary->pal : NULL;
    if (s->bpp == 8 && pal) {
        RGBQUAD q[256];
        for (int i = 0; i < 256; i++)
            q[i] = (RGBQUAD){ pal->entries[i].peBlue, pal->entries[i].peGreen, pal->entries[i].peRed, 0 };
        SetDIBColorTable(s->buf.dc, 0, 256, q);
    }
    *dc = s->buf.dc;
    return DD_OK;
}
static HRESULT WINAPI s_GetFlipStatus(void *self, DWORD f) { return DD_OK; }
UNIMPL2(s_GetOverlayPosition)
static HRESULT WINAPI s_GetPalette(void *self, void **out)
{
    Surface *s = SURF(self);
    if (!s->pal) { *out = NULL; return DDERR_NOPALETTEATTACHED; }
    InterlockedIncrement(&s->pal->ref);
    *out = &s->pal->iface;
    return DD_OK;
}
static HRESULT WINAPI s_GetPixelFormat(void *self, DDPIXELFORMAT *pf) { *pf = SURF(self)->pf; return DD_OK; }
static HRESULT WINAPI s_GetSurfaceDesc(void *self, DDSURFACEDESC2 *sd) { fill_desc(SURF(self), sd, self); return DD_OK; }
static HRESULT WINAPI s_Initialize(void *self, void *dd, DDSURFACEDESC2 *sd) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI s_IsLost(void *self) { return DD_OK; }
static HRESULT WINAPI s_Lock(void *self, RECT *r, DDSURFACEDESC2 *sd, DWORD flags, HANDLE ev)
{
    Surface *s = SURF(self);
    g_stat_locks++;
    fill_desc(s, sd, self);
    sd->dwFlags |= DDSD_LPSURFACE;
    sd->lpSurface = r ? pixel_ptr(s, r->left, r->top) : s->buf.bits;
    if (r) s->locked = *r;
    else SetRect(&s->locked, 0, 0, s->w, s->h);
    if (s->buf.dib) GdiFlush();
    return DD_OK;
}
static HRESULT WINAPI s_ReleaseDC(void *self, HDC dc)
{
    Surface *s = SURF(self);
    GdiFlush();
    if (is_front(s)) present_frame(s, NULL);
    return DD_OK;
}
static HRESULT WINAPI s_Restore(void *self) { return DD_OK; }
static HRESULT WINAPI s_SetClipper(void *self, void *iface)
{
    Surface *s = SURF(self);
    Clipper *c = iface ? CONTAINER(iface, Clipper, iface) : NULL;
    if (c) InterlockedIncrement(&c->ref);
    if (s->clipper) clipper_release(s->clipper);
    s->clipper = c;
    return DD_OK;
}
static HRESULT WINAPI s_SetColorKey(void *self, DWORD flags, DDCOLORKEY *ck)
{
    Surface *s = SURF(self);
    DWORD which = flags & (DDCKEY_SRCBLT | DDCKEY_DESTBLT);
    if (!ck) {
        s->ck_flags &= ~which;
        return DD_OK;
    }
    DDCOLORKEY k = *ck;
    if (!(flags & DDCKEY_COLORSPACE)) k.dwColorSpaceHighValue = k.dwColorSpaceLowValue;
    if (which & DDCKEY_SRCBLT) s->ck_src = k;
    if (which & DDCKEY_DESTBLT) s->ck_dst = k;
    s->ck_flags |= which;
    return DD_OK;
}
UNIMPL2(s_SetOverlayPosition)
static HRESULT WINAPI s_SetPalette(void *self, void *iface)
{
    Surface *s = SURF(self);
    Palette *p = palette_from(iface);
    if (p) InterlockedIncrement(&p->ref);
    if (s->pal) palette_release(s->pal);
    s->pal = p;
    if (is_front(s)) present_frame(s, NULL);
    return DD_OK;
}
static HRESULT WINAPI s_Unlock(void *self, void *p)
{
    Surface *s = SURF(self);
    if (is_front(s)) present_frame(s, &s->locked);
    return DD_OK;
}
UNIMPL5(s_UpdateOverlay)
UNIMPL1(s_UpdateOverlayDisplay)
UNIMPL2(s_UpdateOverlayZOrder)
static HRESULT WINAPI s_GetDDInterface(void *self, void **out)
{
    DDraw *dd = SURF(self)->dd;
    InterlockedIncrement(&dd->ref);
    *out = is7(self) ? &dd->dd7 : &dd->dd1;
    return DD_OK;
}
static HRESULT WINAPI s_PageLock(void *self, DWORD f) { return DD_OK; }
static HRESULT WINAPI s_PageUnlock(void *self, DWORD f) { return DD_OK; }
UNIMPL2(s_SetSurfaceDesc)

static const void *const surf_vtbl[40] = {
    s_QueryInterface, s_AddRef, s_Release, s_AddAttachedSurface, s_AddOverlayDirtyRect, s_Blt, s_BltBatch,
    s_BltFast, s_DeleteAttachedSurface, s_EnumAttachedSurfaces, s_EnumOverlayZOrders, s_Flip,
    s_GetAttachedSurface, s_GetBltStatus, s_GetCaps, s_GetClipper, s_GetColorKey, s_GetDC, s_GetFlipStatus,
    s_GetOverlayPosition, s_GetPalette, s_GetPixelFormat, s_GetSurfaceDesc, s_Initialize, s_IsLost, s_Lock,
    s_ReleaseDC, s_Restore, s_SetClipper, s_SetColorKey, s_SetOverlayPosition, s_SetPalette, s_Unlock,
    s_UpdateOverlay, s_UpdateOverlayDisplay, s_UpdateOverlayZOrder, s_GetDDInterface, s_PageLock,
    s_PageUnlock, s_SetSurfaceDesc,
};

/* IDirectDrawSurface4 and 7 additions */
static HRESULT WINAPI s_SetPrivateData(void *self, REFGUID g, void *data, DWORD size, DWORD flags) { return DD_OK; }
static HRESULT WINAPI s_GetPrivateData(void *self, REFGUID g, void *data, DWORD *size) { return DDERR_NOTFOUND; }
static HRESULT WINAPI s_FreePrivateData(void *self, REFGUID g) { return DD_OK; }
static HRESULT WINAPI s_GetUniquenessValue(void *self, DWORD *v) { *v = 1; return DD_OK; }
static HRESULT WINAPI s_ChangeUniquenessValue(void *self) { return DD_OK; }
static HRESULT WINAPI s_SetPriority(void *self, DWORD p) { return DD_OK; }
static HRESULT WINAPI s_GetPriority(void *self, DWORD *p) { *p = 0; return DD_OK; }
static HRESULT WINAPI s_SetLOD(void *self, DWORD l) { return DD_OK; }
static HRESULT WINAPI s_GetLOD(void *self, DWORD *l) { *l = 0; return DD_OK; }

static const void *const surf7_vtbl[49] = {
    s_QueryInterface, s_AddRef, s_Release, s_AddAttachedSurface, s_AddOverlayDirtyRect, s_Blt, s_BltBatch,
    s_BltFast, s_DeleteAttachedSurface, s_EnumAttachedSurfaces, s_EnumOverlayZOrders, s_Flip,
    s_GetAttachedSurface, s_GetBltStatus, s_GetCaps, s_GetClipper, s_GetColorKey, s_GetDC, s_GetFlipStatus,
    s_GetOverlayPosition, s_GetPalette, s_GetPixelFormat, s_GetSurfaceDesc, s_Initialize, s_IsLost, s_Lock,
    s_ReleaseDC, s_Restore, s_SetClipper, s_SetColorKey, s_SetOverlayPosition, s_SetPalette, s_Unlock,
    s_UpdateOverlay, s_UpdateOverlayDisplay, s_UpdateOverlayZOrder, s_GetDDInterface, s_PageLock,
    s_PageUnlock, s_SetSurfaceDesc, s_SetPrivateData, s_GetPrivateData, s_FreePrivateData, s_GetUniquenessValue,
    s_ChangeUniquenessValue, s_SetPriority, s_GetPriority, s_SetLOD, s_GetLOD,
};
