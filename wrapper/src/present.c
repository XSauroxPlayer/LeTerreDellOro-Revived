/* Shows the game's virtual screen (the display mode it set: 640x480, 800x600 or 1024x768) scaled into its window,
   borderless full screen or a normal window (Alt+Enter switches), with Direct3D 11 or GDI. The game keeps
   believing that its window is the whole screen at the mode size: the user32 functions it reads the window with
   are hooked and answer in virtual coordinates (the mouse itself comes from DirectInput).
   The game thread only notes what changed; a thread of ours converts and shows the latest picture once per
   refresh, so the game never waits for the vsync of the real screen. The intro movies (video.c) go through the
   same path, shown in a window of their own before the game opens its window. */
#define COBJMACROS
#include "dd.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <stdlib.h>

enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_NEAREST };

static struct {
    BOOL windowed;
    int filter;
    BOOL integer_scale;
    BOOL capture_mouse;         /* the cursor stays inside the picture while the game is in front (full screen) */
    BOOL gpu;
} cfg = { FALSE, FILTER_SHARP, FALSE, TRUE, TRUE };

static HWND g_hwnd;                     /* the game window, once the game set a display mode */
static int g_vw = 640, g_vh = 480;      /* virtual screen */
static int g_aw = 4, g_ah = 3;          /* the aspect it is shown with */
static RECT g_dst;                      /* picture rect in client coordinates */
static BOOL g_placing;                  /* we are moving the window ourselves */
static WNDPROC g_game_proc;
static DWORD *g_frame;                  /* the last frame, BGRA, g_vw x g_vh */
static CRITICAL_SECTION g_lock;         /* g_frame, g_vw, g_vh, g_dst between the game and the present thread */
static HANDLE g_wake;                   /* set when there is something to show */
static HANDLE g_released;               /* set by the present thread once it let go of a window */
static volatile LONG g_dirty, g_updates, g_presents, g_pictures;
static volatile LONGLONG g_convert_ticks;  /* QPC ticks the present thread spent converting frames */
static Surface *g_front;                   /* the primary surface to show (under g_lock) */
static RECT g_changed;                     /* its part changed since the last conversion (under g_lock) */

static BOOL (WINAPI *real_SetWindowPos)(HWND, HWND, int, int, int, int, UINT);
static BOOL (WINAPI *real_MoveWindow)(HWND, int, int, int, int, BOOL);
static BOOL (WINAPI *real_GetCursorPos)(POINT *);
static BOOL (WINAPI *real_SetCursorPos)(int, int);
static BOOL (WINAPI *real_ClipCursor)(const RECT *);
static BOOL (WINAPI *real_ScreenToClient)(HWND, POINT *);
static BOOL (WINAPI *real_ClientToScreen)(HWND, POINT *);
static int (WINAPI *real_MapWindowPoints)(HWND, HWND, POINT *, UINT);
static BOOL (WINAPI *real_GetClientRect)(HWND, RECT *);
static BOOL (WINAPI *real_GetWindowRect)(HWND, RECT *);
static DWORD (WINAPI *real_GetMessagePos)(void);
static HWND (WINAPI *real_WindowFromPoint)(POINT);
static int (WINAPI *real_GetSystemMetrics)(int);
static BOOL (WINAPI *real_PeekMessageA)(MSG *, HWND, UINT, UINT, UINT);
static BOOL (WINAPI *real_GetMessageA)(MSG *, HWND, UINT, UINT);

void present_config(const char *ini)
{
    InitializeCriticalSection(&g_lock);
    char buf[32];
    GetPrivateProfileStringA("display", "mode", "fullscreen", buf, sizeof buf, ini);
    cfg.windowed = !lstrcmpiA(buf, "window") || !lstrcmpiA(buf, "windowed");
    GetPrivateProfileStringA("display", "filter", "sharp", buf, sizeof buf, ini);
    cfg.filter = !lstrcmpiA(buf, "smooth") ? FILTER_SMOOTH : !lstrcmpiA(buf, "nearest") ? FILTER_NEAREST : FILTER_SHARP;
    cfg.integer_scale = GetPrivateProfileIntA("display", "integer_scale", 0, ini) != 0;
    GetPrivateProfileStringA("display", "renderer", "gpu", buf, sizeof buf, ini);
    cfg.gpu = lstrcmpiA(buf, "gdi") != 0;
    cfg.capture_mouse = GetPrivateProfileIntA("mouse", "capture", 1, ini) != 0;
    log_line("display: %s, filter %s, integer scale %d, %s, mouse capture %d", cfg.windowed ? "window" : "full screen",
             cfg.filter == FILTER_SMOOTH ? "smooth" : cfg.filter == FILTER_NEAREST ? "nearest" : "sharp",
             cfg.integer_scale, cfg.gpu ? "Direct3D 11" : "GDI", cfg.capture_mouse);
}

/* ---- geometry ---- */

static void fit_picture(void)
{
    RECT rc;
    real_GetClientRect(g_hwnd, &rc);
    /* the picture keeps the aspect g_aw:g_ah (the mode's own; 4:3 for movies) */
    int aw = rc.right, ah = rc.bottom, w, h;
    int k = min(aw / g_vw, ah / g_vh);
    if (cfg.integer_scale && k >= 1 && g_vw * g_ah == g_vh * g_aw) {
        w = g_vw * k;
        h = g_vh * k;
    } else if (aw * g_ah > ah * g_aw) {
        h = ah;
        w = ah * g_aw / g_ah;
    } else {
        w = aw;
        h = aw * g_ah / g_aw;
    }
    EnterCriticalSection(&g_lock);
    SetRect(&g_dst, (aw - w) / 2, (ah - h) / 2, (aw - w) / 2 + w, (ah - h) / 2 + h);
    LeaveCriticalSection(&g_lock);
}

static void place_window(void)
{
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    g_placing = TRUE;
    if (cfg.windowed) {
        RECT work = mi.rcWork;
        int k = max(1, min((work.right - work.left) * 9 / 10 / g_vw, (work.bottom - work.top) * 9 / 10 / g_vh));
        RECT r = { 0, 0, g_vw * k, g_vh * k };
        DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
        SetWindowLongA(g_hwnd, GWL_STYLE, style);
        SetWindowLongA(g_hwnd, GWL_EXSTYLE, GetWindowLongA(g_hwnd, GWL_EXSTYLE) & ~WS_EX_TOPMOST);
        AdjustWindowRect(&r, style, FALSE);
        int w = r.right - r.left, h = r.bottom - r.top;
        real_SetWindowPos(g_hwnd, HWND_NOTOPMOST, work.left + ((work.right - work.left) - w) / 2,
                          work.top + ((work.bottom - work.top) - h) / 2, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        RECT m = mi.rcMonitor;
        SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowLongA(g_hwnd, GWL_EXSTYLE, GetWindowLongA(g_hwnd, GWL_EXSTYLE) &
                       ~(WS_EX_TOPMOST | WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_DLGMODALFRAME | WS_EX_STATICEDGE));
        real_SetWindowPos(g_hwnd, HWND_NOTOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top,
                          SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    g_placing = FALSE;
    fit_picture();
}

/* client point of the game window -> virtual screen point */
static POINT to_virtual(POINT c)
{
    int dw = g_dst.right - g_dst.left, dh = g_dst.bottom - g_dst.top;
    POINT v = { 0, 0 };
    if (dw > 0 && dh > 0) {
        /* the game pixel under the screen pixel: truncated, not rounded (MulDiv rounds, so at 2x the second
           screen pixel became game pixel 1 and the edge scroll, which wants x < 1, did not start) */
        v.x = (LONG)((LONGLONG)(c.x - g_dst.left) * g_vw / dw);
        v.y = (LONG)((LONGLONG)(c.y - g_dst.top) * g_vh / dh);
    }
    v.x = max(0, min(g_vw - 1, v.x));
    v.y = max(0, min(g_vh - 1, v.y));
    return v;
}

/* virtual screen point -> real screen point (the center of the virtual pixel) */
static POINT to_screen(POINT v)
{
    int dw = g_dst.right - g_dst.left, dh = g_dst.bottom - g_dst.top;
    POINT s = { g_dst.left + MulDiv(v.x, dw, g_vw) + dw / g_vw / 2, g_dst.top + MulDiv(v.y, dh, g_vh) + dh / g_vh / 2 };
    real_ClientToScreen(g_hwnd, &s);
    return s;
}

static POINT cursor_virtual(void)
{
    POINT p;
    real_GetCursorPos(&p);
    real_ScreenToClient(g_hwnd, &p);
    return to_virtual(p);
}

/* input.c: where the Windows cursor is in the game's screen; FALSE when the game is not in front or the cursor
   is not over the picture (window mode). */
BOOL present_mouse_virtual(POINT *v)
{
    if (!g_hwnd || !g_game_proc || GetForegroundWindow() != g_hwnd) return FALSE;
    POINT p;
    real_GetCursorPos(&p);
    real_ScreenToClient(g_hwnd, &p);
    if (!PtInRect(&g_dst, p)) return FALSE;
    *v = to_virtual(p);
    return TRUE;
}

/* In full screen the cursor stays inside the picture while the game is in front. */
static void confine_cursor(void)
{
    static BOOL clipped;
    if (!cfg.capture_mouse || cfg.windowed || GetForegroundWindow() != g_hwnd || IsIconic(g_hwnd)) {
        if (clipped) real_ClipCursor(NULL);
        clipped = FALSE;
        return;
    }
    POINT a = { g_dst.left, g_dst.top }, b = { g_dst.right, g_dst.bottom };
    real_ClientToScreen(g_hwnd, &a);
    real_ClientToScreen(g_hwnd, &b);
    RECT want = { a.x, a.y, b.x, b.y }, now;
    GetClipCursor(&now);
    if (!clipped || !EqualRect(&want, &now)) real_ClipCursor(&want);
    clipped = TRUE;
}

/* ---- Direct3D 11 ---- */

static const char shader_src[] =
    "cbuffer c : register(b0) { float2 tex_size; float2 scale; int filter; int3 pad; };\n"
    "Texture2D tex : register(t0);\n"
    "SamplerState smp_linear : register(s0);\n"
    "SamplerState smp_point : register(s1);\n"
    "struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "V vs(uint id : SV_VertexID) {\n"
    "    V o; float2 t = float2(id & 1, id >> 1);\n"
    "    o.pos = float4(t.x * 2 - 1, 1 - t.y * 2, 0, 1); o.uv = t; return o;\n"
    "}\n"
    /* sharp bilinear: each texel stays a flat square, only the border pixels between texels are blended */
    "float4 ps(V i) : SV_Target {\n"
    "    if (filter == 1) return float4(tex.Sample(smp_linear, i.uv).rgb, 1);\n"
    "    if (filter == 2) return float4(tex.Sample(smp_point, i.uv).rgb, 1);\n"
    "    float2 texel = i.uv * tex_size;\n"
    "    float2 d = frac(texel) - 0.5;\n"
    "    float2 range = 0.5 - 0.5 / scale;\n"
    "    float2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n"
    "    return float4(tex.Sample(smp_linear, (floor(texel) + f) / tex_size).rgb, 1);\n"
    "}\n";

typedef struct { float tex_w, tex_h, scale_x, scale_y; int filter, pad[3]; } Consts;

static struct {
    BOOL failed;
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    IDXGIFactory2 *factory;
    IDXGISwapChain1 *swap;
    ID3D11RenderTargetView *rtv;
    int swap_w, swap_h;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11SamplerState *smp[2];
    ID3D11Buffer *cbuf;
    HWND swap_hwnd;
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    int tex_w, tex_h;
} gpu;

static ID3DBlob *compile(pD3DCompile fn, const char *entry, const char *profile)
{
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = fn(shader_src, sizeof shader_src - 1, "present.hlsl", NULL, NULL, entry, profile,
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) log_line("GPU: shader %s does not compile: %s", entry, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
    if (err) ID3D10Blob_Release(err);
    return SUCCEEDED(hr) ? code : NULL;
}

static BOOL gpu_setup(void)
{
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 }, got;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   ARRAYSIZE(levels), D3D11_SDK_VERSION, &gpu.dev, &got, &gpu.ctx);
    if (FAILED(hr)) {
        log_line("GPU: no Direct3D 11 device (0x%08lx)", (unsigned long)hr);
        return FALSE;
    }
    IDXGIDevice *dxdev = NULL;
    IDXGIAdapter *adapter = NULL;
    DXGI_ADAPTER_DESC ad = { 0 };
    if (SUCCEEDED(ID3D11Device_QueryInterface(gpu.dev, &IID_IDXGIDevice, (void **)&dxdev)) &&
        SUCCEEDED(IDXGIDevice_GetAdapter(dxdev, &adapter))) {
        IDXGIAdapter_GetDesc(adapter, &ad);
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&gpu.factory);
    }
    if (adapter) IDXGIAdapter_Release(adapter);
    if (dxdev) IDXGIDevice_Release(dxdev);
    if (!gpu.factory) return FALSE;

    HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
    pD3DCompile fn = m ? (pD3DCompile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    if (!fn) {
        log_line("GPU: d3dcompiler_47.dll not available");
        return FALSE;
    }
    ID3DBlob *vs = compile(fn, "vs", "vs_4_0"), *ps = compile(fn, "ps", "ps_4_0");
    BOOL ok = vs && ps &&
              SUCCEEDED(ID3D11Device_CreateVertexShader(gpu.dev, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &gpu.vs)) &&
              SUCCEEDED(ID3D11Device_CreatePixelShader(gpu.dev, ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps), NULL, &gpu.ps));
    if (vs) ID3D10Blob_Release(vs);
    if (ps) ID3D10Blob_Release(ps);
    if (!ok) return FALSE;

    for (int i = 0; i < 2; i++) {
        D3D11_SAMPLER_DESC sd = { i ? D3D11_FILTER_MIN_MAG_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP,
                                  D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, { 0 }, 0, D3D11_FLOAT32_MAX };
        if (FAILED(ID3D11Device_CreateSamplerState(gpu.dev, &sd, &gpu.smp[i]))) return FALSE;
    }
    D3D11_BUFFER_DESC bd = { sizeof(Consts), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
    if (FAILED(ID3D11Device_CreateBuffer(gpu.dev, &bd, NULL, &gpu.cbuf))) return FALSE;
    log_line("GPU: %ls, feature level %x", ad.Description, got);
    return TRUE;
}

static BOOL gpu_ready(void)
{
    if (gpu.dev && gpu.ps) return TRUE;
    if (gpu.failed || !cfg.gpu) return FALSE;
    if (!gpu_setup()) {
        log_line("GPU: setup failed: showing frames with GDI");
        gpu.failed = TRUE;
        return FALSE;
    }
    return TRUE;
}

/* The swap chain belongs to one window: dropped when the picture moves to another one (movie -> game). */
static void swap_drop(void)
{
    if (gpu.rtv) ID3D11RenderTargetView_Release(gpu.rtv);
    if (gpu.swap) IDXGISwapChain1_Release(gpu.swap);
    gpu.rtv = NULL;
    gpu.swap = NULL;
    gpu.swap_hwnd = NULL;
    if (gpu.ctx) {
        ID3D11DeviceContext_OMSetRenderTargets(gpu.ctx, 0, NULL, NULL);
        ID3D11DeviceContext_Flush(gpu.ctx);
    }
}

static BOOL swap_ready(int w, int h)
{
    if (gpu.swap && gpu.swap_hwnd != g_hwnd) swap_drop();
    if (!gpu.swap) {
        DXGI_SWAP_CHAIN_DESC1 d = { w, h, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, { 1, 0 }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
                                    DXGI_SCALING_NONE, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_IGNORE, 0 };
        HRESULT hr = IDXGIFactory2_CreateSwapChainForHwnd(gpu.factory, (IUnknown *)gpu.dev, g_hwnd, &d, NULL, NULL, &gpu.swap);
        if (FAILED(hr)) {
            log_line("GPU: no swap chain (0x%08lx): showing frames with GDI", (unsigned long)hr);
            gpu.failed = TRUE;
            return FALSE;
        }
        IDXGIFactory2_MakeWindowAssociation(gpu.factory, g_hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        gpu.swap_hwnd = g_hwnd;
    } else if (w != gpu.swap_w || h != gpu.swap_h) {
        if (gpu.rtv) ID3D11RenderTargetView_Release(gpu.rtv);
        gpu.rtv = NULL;
        ID3D11DeviceContext_OMSetRenderTargets(gpu.ctx, 0, NULL, NULL);
        IDXGISwapChain1_ResizeBuffers(gpu.swap, 0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    }
    gpu.swap_w = w;
    gpu.swap_h = h;
    if (!gpu.rtv) {
        ID3D11Texture2D *bb = NULL;
        IDXGISwapChain1_GetBuffer(gpu.swap, 0, &IID_ID3D11Texture2D, (void **)&bb);
        if (bb) {
            ID3D11Device_CreateRenderTargetView(gpu.dev, (ID3D11Resource *)bb, NULL, &gpu.rtv);
            ID3D11Texture2D_Release(bb);
        }
    }
    return gpu.rtv != NULL;
}

static BOOL texture_ready(int w, int h)
{
    if (gpu.tex && gpu.tex_w == w && gpu.tex_h == h) return TRUE;
    if (gpu.srv) ID3D11ShaderResourceView_Release(gpu.srv);
    if (gpu.tex) ID3D11Texture2D_Release(gpu.tex);
    gpu.srv = NULL;
    gpu.tex = NULL;
    D3D11_TEXTURE2D_DESC td = { w, h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
    if (FAILED(ID3D11Device_CreateTexture2D(gpu.dev, &td, NULL, &gpu.tex)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(gpu.dev, (ID3D11Resource *)gpu.tex, NULL, &gpu.srv)))
        return FALSE;
    gpu.tex_w = w;
    gpu.tex_h = h;
    return TRUE;
}

static BOOL gpu_show(const RECT *client)
{
    if (!gpu_ready() || !swap_ready(client->right, client->bottom) || !texture_ready(g_vw, g_vh)) return FALSE;
    EnterCriticalSection(&g_lock);
    BOOL same = g_frame && gpu.tex_w == g_vw && gpu.tex_h == g_vh; /* the game may have changed the mode meanwhile */
    if (same) ID3D11DeviceContext_UpdateSubresource(gpu.ctx, (ID3D11Resource *)gpu.tex, 0, NULL, g_frame, g_vw * 4, 0);
    LeaveCriticalSection(&g_lock);
    if (!same) return TRUE;
    int dw = g_dst.right - g_dst.left, dh = g_dst.bottom - g_dst.top;
    Consts c = { (float)g_vw, (float)g_vh, (float)dw / g_vw, (float)dh / g_vh, cfg.filter };
    if (cfg.filter == FILTER_SHARP && (dw < g_vw || dh < g_vh)) c.filter = FILTER_SMOOTH; /* shrinking: average */
    ID3D11DeviceContext_UpdateSubresource(gpu.ctx, (ID3D11Resource *)gpu.cbuf, 0, NULL, &c, 0, 0);
    static const float black[4] = { 0, 0, 0, 1 };
    ID3D11DeviceContext_OMSetRenderTargets(gpu.ctx, 1, &gpu.rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(gpu.ctx, gpu.rtv, black);
    D3D11_VIEWPORT vp = { (float)g_dst.left, (float)g_dst.top, (float)dw, (float)dh, 0, 1 };
    ID3D11DeviceContext_RSSetViewports(gpu.ctx, 1, &vp);
    ID3D11DeviceContext_IASetPrimitiveTopology(gpu.ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(gpu.ctx, NULL);
    ID3D11DeviceContext_VSSetShader(gpu.ctx, gpu.vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(gpu.ctx, gpu.ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(gpu.ctx, 0, 1, &gpu.cbuf);
    ID3D11DeviceContext_PSSetSamplers(gpu.ctx, 0, 2, gpu.smp);
    ID3D11DeviceContext_PSSetShaderResources(gpu.ctx, 0, 1, &gpu.srv);
    ID3D11DeviceContext_Draw(gpu.ctx, 4, 0);
    HRESULT hr = IDXGISwapChain1_Present(gpu.swap, 1, 0); /* waits for the vsync: on our thread only */
    if (FAILED(hr)) log_once("GPU: Present failed (0x%08lx)", (unsigned long)hr);
    return TRUE;
}

static void gdi_show(const RECT *rc)
{
    HDC dc = GetDC(g_hwnd);
    HBRUSH black = GetStockObject(BLACK_BRUSH);
    RECT bars[4] = {
        { 0, 0, rc->right, g_dst.top }, { 0, g_dst.bottom, rc->right, rc->bottom },
        { 0, g_dst.top, g_dst.left, g_dst.bottom }, { g_dst.right, g_dst.top, rc->right, g_dst.bottom },
    };
    for (int i = 0; i < 4; i++) if (!IsRectEmpty(&bars[i])) FillRect(dc, &bars[i], black);
    SetStretchBltMode(dc, cfg.filter == FILTER_SMOOTH ? HALFTONE : COLORONCOLOR);
    SetBrushOrgEx(dc, 0, 0, NULL);
    EnterCriticalSection(&g_lock);
    BITMAPINFOHEADER bi = { sizeof bi, g_vw, -g_vh, 1, 32, BI_RGB };
    if (g_frame) StretchDIBits(dc, g_dst.left, g_dst.top, g_dst.right - g_dst.left, g_dst.bottom - g_dst.top, 0, 0, g_vw, g_vh, g_frame,
                  (BITMAPINFO *)&bi, DIB_RGB_COLORS, SRCCOPY);
    LeaveCriticalSection(&g_lock);
    ReleaseDC(g_hwnd, dc);
}

/* Shows g_frame (present thread only). */
static void show(void)
{
    if (gpu.swap && gpu.swap_hwnd != g_hwnd) swap_drop();
    if (!g_hwnd && !gpu.swap) SetEvent(g_released);
    if (!g_hwnd || !g_frame || !IsWindow(g_hwnd) || IsIconic(g_hwnd)) return;
    RECT rc;
    real_GetClientRect(g_hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    static RECT last_client;
    if (!EqualRect(&rc, &last_client)) {
        last_client = rc;
        fit_picture();
    }
    if (!gpu_show(&rc)) gdi_show(&rc);
    g_presents++;
}

static void convert_frame(void);

static void request_show(void)
{
    InterlockedExchange(&g_dirty, 1);
    SetEvent(g_wake);
}

static DWORD WINAPI present_thread(void *arg)
{
    LARGE_INTEGER freq, start, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    for (;;) {
        WaitForSingleObject(g_wake, 500);
        if (InterlockedExchange(&g_dirty, 0)) {
            LONGLONG t0 = qpc();
            EnterCriticalSection(&g_lock);
            convert_frame();
            if (g_log_level >= 2 && g_frame) { /* statistics: how many different pictures the game shows */
                static DWORD last;
                DWORD h = 2166136261u;
                for (size_t i = 0; i < (size_t)g_vw * g_vh; i += 7) h = (h ^ g_frame[i]) * 16777619u;
                if (h != last) g_pictures++;
                last = h;
            }
            LeaveCriticalSection(&g_lock);
            g_convert_ticks += qpc() - t0;
            show();
        }
        QueryPerformanceCounter(&now);
        if (now.QuadPart - start.QuadPart >= 2 * freq.QuadPart) { /* statistics for the log */
            LONGLONG ticks = g_stat_ticks, px = g_stat_blt_px, conv = g_convert_ticks;
            g_stat_ticks = g_stat_blt_px = g_convert_ticks = 0;
            log_debug("2 s: %ld screen updates, %ld frames shown, %ld different; game: %ld blits (%lld kpixels), %ld locks, %ld GetDC; "
                      "%.0f ms in Blt; %.0f ms converting frames on our thread", InterlockedExchange(&g_updates, 0), InterlockedExchange(&g_presents, 0), InterlockedExchange(&g_pictures, 0),
                      InterlockedExchange(&g_stat_blts, 0), px / 1000, InterlockedExchange(&g_stat_locks, 0),
                      InterlockedExchange(&g_stat_dcs, 0), ticks * 1000.0 / freq.QuadPart,
                      conv * 1000.0 / freq.QuadPart);
            start = now;
        }
    }
}

/* ---- frames ---- */

/* Tests: with SOG_SHOTS=n in the environment, every n seconds the shown frame is saved as shots\<ms>.bmp next
   to the game, so tests see the game even when its window is covered. */
static void save_shot_if_due(void)
{
    static DWORD every, next;
    if (!every) {
        char v[16];
        every = GetEnvironmentVariableA("SOG_SHOTS", v, sizeof v) ? max(1, atoi(v)) * 1000 : MAXDWORD;
        next = GetTickCount() + every;
    }
    if (every == MAXDWORD || GetTickCount() < next) return;
    next = GetTickCount() + every;
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    lstrcpyA(strrchr(path, '\\') + 1, "shots");
    CreateDirectoryA(path, NULL);
    wsprintfA(path + lstrlenA(path), "\\%06lu.bmp", log_ms());
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    BITMAPINFOHEADER ih = { sizeof ih, g_vw, -g_vh, 1, 32, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof ih + g_vw * g_vh * 4, 0, 0, sizeof fh + sizeof ih };
    DWORD n;
    WriteFile(f, &fh, sizeof fh, &n, NULL);
    WriteFile(f, &ih, sizeof ih, &n, NULL);
    WriteFile(f, g_frame, g_vw * g_vh * 4, &n, NULL);
    CloseHandle(f);
}

/* Converts the changed part of the primary surface into g_frame (present thread, under g_lock). The game may be
   drawing into it meanwhile, as it would on a real primary surface. */
static void convert_frame(void)
{
    Surface *front = g_front;
    if (!front || IsRectEmpty(&g_changed) || front->w != g_vw || front->h != g_vh) return;
    RECT r = g_changed;
    SetRectEmpty(&g_changed);
    if (!g_frame) {
        g_frame = malloc((size_t)g_vw * g_vh * 4);
        if (!g_frame) return;
        SetRect(&r, 0, 0, g_vw, g_vh);
    }
    if (front->bpp == 16) {
        for (int y = r.top; y < r.bottom; y++) {
            const WORD *src = (const WORD *)(front->buf.bits + y * front->pitch);
            DWORD *dst = g_frame + (size_t)y * g_vw;
            for (int x = r.left; x < r.right; x++) {
                DWORD p = src[x], r5 = p >> 11, g6 = (p >> 5) & 63, b5 = p & 31;
                dst[x] = 0xFF000000 | (r5 << 19 | (r5 >> 2) << 16) | (g6 << 10 | (g6 >> 4) << 8) | (b5 << 3 | b5 >> 2);
            }
        }
    } else if (front->bpp == 8) {
        DWORD lut[256];
        const Palette *pal = front->pal;
        for (int i = 0; i < 256; i++)
            lut[i] = pal ? 0xFF000000 | pal->entries[i].peRed << 16 | pal->entries[i].peGreen << 8 | pal->entries[i].peBlue
                         : 0xFF000000 | i * 0x010101;
        for (int y = 0; y < g_vh; y++) {
            const BYTE *src = front->buf.bits + y * front->pitch;
            DWORD *dst = g_frame + (size_t)y * g_vw;
            for (int x = 0; x < g_vw; x++) dst[x] = lut[src[x]];
        }
    } else {
        log_once("present: %d-bit primary surface not supported", front->bpp);
    }
    save_shot_if_due();
}

/* Game thread: the primary surface changed (in `changed`, NULL: anywhere). */
void present_frame(Surface *front, const RECT *changed)
{
    if (!g_hwnd || front->w != g_vw || front->h != g_vh) return;
    RECT r = { 0, 0, g_vw, g_vh };
    if (changed && !IntersectRect(&r, &r, changed)) return;
    EnterCriticalSection(&g_lock);
    g_front = front;
    UnionRect(&g_changed, &g_changed, &r);
    LeaveCriticalSection(&g_lock);
    InterlockedIncrement(&g_updates);
    confine_cursor();
    request_show();
}

/* The surface is being destroyed. */
void present_forget(Surface *s)
{
    EnterCriticalSection(&g_lock);
    if (g_front == s) g_front = NULL;
    LeaveCriticalSection(&g_lock);
}

/* ---- the game window ---- */

static BOOL is_alt_enter(UINT msg, WPARAM wp, LPARAM lp)
{
    return msg == WM_SYSKEYDOWN && wp == VK_RETURN && (lp & (1 << 29)) && !(lp & (1 << 30));
}

static void toggle_window(void) /* Alt+Enter: full screen <-> window */
{
    cfg.windowed = !cfg.windowed;
    log_line("Alt+Enter: %s", cfg.windowed ? "window" : "full screen");
    place_window();
    request_show();
}

static LRESULT CALLBACK game_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SYSKEYDOWN:
        if (is_alt_enter(msg, wp, lp)) {
            toggle_window();
            return 0;
        }
        break;
    case WM_SYSCHAR:
        if (wp == VK_RETURN) return 0;
        break;
    case WM_SIZE:
    case WM_PAINT: {
        LRESULT r = CallWindowProcA(g_game_proc, h, msg, wp, lp);
        if (msg == WM_PAINT) ValidateRect(h, NULL);
        request_show();
        return r;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR: /* the game draws its own cursor (DirectInput mouse) */
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(NULL);
            return TRUE;
        }
        break;
    }
    return CallWindowProcA(g_game_proc, h, msg, wp, lp);
}

static void start_thread(void)
{
    if (g_wake) return;
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_released = CreateEventA(NULL, FALSE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, present_thread, NULL, 0, NULL));
}

/* The picture is w x h and goes to hwnd from now on. Movies are shown 4:3, the screen they were made for
   (intro1.avi is 352x288, a PAL video size with non-square pixels); the game's modes with their own aspect. */
static void attach(HWND hwnd, int w, int h, BOOL movie)
{
    g_aw = movie ? 4 : w;
    g_ah = movie ? 3 : h;
    EnterCriticalSection(&g_lock);
    if (w != g_vw || h != g_vh) {
        free(g_frame);
        g_frame = NULL;
    }
    g_vw = w;
    g_vh = h;
    g_hwnd = hwnd;
    LeaveCriticalSection(&g_lock);
    place_window();
}

void present_set_mode(HWND hwnd, int w, int h)
{
    if (!hwnd) {
        log_line("SetDisplayMode before SetCooperativeLevel: no window to show the game in");
        return;
    }
    start_thread();
    BOOL first = !g_game_proc;
    attach(hwnd, w, h, FALSE);
    if (first) {
        g_game_proc = (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)game_proc);
        SetForegroundWindow(hwnd); /* as full-screen exclusive mode did */
    }
    log_line("virtual screen %dx%d shown at %s in the window", w, h, fmt_rect(&g_dst));
}

void present_movie_frame(HWND hwnd, const DWORD *frame, int w, int h)
{
    start_thread();
    if (!frame) { /* the movie is over: the present thread lets go of its window before it is destroyed */
        if (g_hwnd != hwnd) return;
        EnterCriticalSection(&g_lock);
        g_hwnd = NULL;
        LeaveCriticalSection(&g_lock);
        ResetEvent(g_released);
        request_show();
        WaitForSingleObject(g_released, 1000);
        return;
    }
    if (g_hwnd != hwnd || w != g_vw || h != g_vh) {
        attach(hwnd, w, h, TRUE);
        SetForegroundWindow(hwnd);
        log_line("movie %dx%d shown at %s", w, h, fmt_rect(&g_dst));
    }
    EnterCriticalSection(&g_lock);
    if (!g_frame) g_frame = malloc((size_t)w * h * 4);
    if (g_frame) memcpy(g_frame, frame, (size_t)w * h * 4);
    g_front = NULL;
    LeaveCriticalSection(&g_lock);
    InterlockedIncrement(&g_updates);
    request_show();
}

/* ---- hooks on the game modules' user32 imports ---- */

static BOOL is_game(HWND h) { return g_hwnd && h == g_hwnd; }
static BOOL is_screen(HWND h) { return !h || h == GetDesktopWindow(); }

static BOOL WINAPI my_SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    if (is_game(h) && !g_placing) { /* Roby.exe puts its window back at -3,-3 645x485 again and again */
        log_once("game SetWindowPos %d,%d %dx%d flags 0x%x: keeping our placement", x, y, cx, cy, flags);
        return TRUE;
    }
    return real_SetWindowPos(h, after, x, y, cx, cy, flags);
}

static BOOL WINAPI my_MoveWindow(HWND h, int x, int y, int cx, int cy, BOOL repaint)
{
    if (is_game(h)) {
        log_debug("game MoveWindow %d,%d %dx%d: keeping our placement", x, y, cx, cy);
        return TRUE;
    }
    return real_MoveWindow(h, x, y, cx, cy, repaint);
}

static BOOL WINAPI my_GetCursorPos(POINT *p)
{
    if (!g_hwnd) return real_GetCursorPos(p);
    *p = cursor_virtual();
    return TRUE;
}

static BOOL WINAPI my_SetCursorPos(int x, int y)
{
    if (!g_hwnd) return real_SetCursorPos(x, y);
    POINT s = to_screen((POINT){ x, y });
    return real_SetCursorPos(s.x, s.y);
}

static DWORD WINAPI my_GetMessagePos(void)
{
    if (!g_hwnd) return real_GetMessagePos();
    POINT v = cursor_virtual();
    return MAKELONG(v.x, v.y);
}

/* The game window is the whole virtual screen: screen, client and virtual coordinates are the same. */
static BOOL WINAPI my_ScreenToClient(HWND h, POINT *p) { return is_game(h) ? TRUE : real_ScreenToClient(h, p); }
static BOOL WINAPI my_ClientToScreen(HWND h, POINT *p) { return is_game(h) ? TRUE : real_ClientToScreen(h, p); }

static int WINAPI my_MapWindowPoints(HWND from, HWND to, POINT *p, UINT n)
{
    if ((is_game(from) && (is_screen(to) || is_game(to))) || (is_game(to) && is_screen(from))) return 0;
    return real_MapWindowPoints(from, to, p, n);
}

static BOOL WINAPI my_GetClientRect(HWND h, RECT *r)
{
    if (!is_game(h)) return real_GetClientRect(h, r);
    SetRect(r, 0, 0, g_vw, g_vh);
    return TRUE;
}

static BOOL WINAPI my_GetWindowRect(HWND h, RECT *r)
{
    if (!is_game(h)) return real_GetWindowRect(h, r);
    SetRect(r, 0, 0, g_vw, g_vh);
    return TRUE;
}

static HWND WINAPI my_WindowFromPoint(POINT p)
{
    if (!g_hwnd) return real_WindowFromPoint(p);
    return real_WindowFromPoint(to_screen(p));
}

static int WINAPI my_GetSystemMetrics(int i)
{
    if (g_hwnd && (i == SM_CXSCREEN || i == SM_CXFULLSCREEN || i == SM_CXVIRTUALSCREEN)) return g_vw;
    if (g_hwnd && (i == SM_CYSCREEN || i == SM_CYFULLSCREEN || i == SM_CYVIRTUALSCREEN)) return g_vh;
    return real_GetSystemMetrics(i);
}

static BOOL WINAPI my_ClipCursor(const RECT *r)
{
    if (!g_hwnd || !r) return cfg.capture_mouse ? real_ClipCursor(r) : TRUE;
    POINT a = to_screen((POINT){ r->left, r->top }), b = to_screen((POINT){ r->right, r->bottom });
    RECT out = { a.x, a.y, b.x, b.y };
    return real_ClipCursor(&out);
}

/* Mouse messages of the game window come in client coordinates of the real window: make them virtual. */
/* A message the game takes from its queue: mouse coordinates in the virtual screen. Alt+Enter is ours (the game
   reads its keys from the queue without dispatching them): it becomes WM_NULL, handled when it leaves the queue. */
static void fix_message(MSG *m, BOOL removed)
{
    if (!g_hwnd) return;
    if (is_game(m->hwnd) && (is_alt_enter(m->message, m->wParam, m->lParam) ||
                             (m->message == WM_SYSCHAR && m->wParam == VK_RETURN))) {
        if (removed && m->message == WM_SYSKEYDOWN) toggle_window();
        m->message = WM_NULL;
        return;
    }
    if (m->message >= WM_MOUSEFIRST && m->message <= WM_MOUSELAST && m->message != WM_MOUSEWHEEL && is_game(m->hwnd)) {
        POINT v = to_virtual((POINT){ (short)LOWORD(m->lParam), (short)HIWORD(m->lParam) });
        m->lParam = MAKELPARAM(v.x, v.y);
    }
    POINT pt = m->pt;
    real_ScreenToClient(g_hwnd, &pt);
    m->pt = to_virtual(pt);
}

static BOOL WINAPI my_PeekMessageA(MSG *m, HWND h, UINT mn, UINT mx, UINT rm)
{
    BOOL r = real_PeekMessageA(m, h, mn, mx, rm);
    if (g_hwnd) confine_cursor();
    if (r) fix_message(m, (rm & PM_REMOVE) != 0);
    return r;
}

static BOOL WINAPI my_GetMessageA(MSG *m, HWND h, UINT mn, UINT mx)
{
    BOOL r = real_GetMessageA(m, h, mn, mx);
    if (r > 0) fix_message(m, TRUE);
    return r;
}

#define HOOK(mod, fn) hook_iat(mod, "user32.dll", #fn, my_##fn, (void **)&real_##fn)

void present_install_hooks(HMODULE mod)
{
    HOOK(mod, SetWindowPos);
    HOOK(mod, MoveWindow);
    HOOK(mod, GetCursorPos);
    HOOK(mod, SetCursorPos);
    HOOK(mod, ClipCursor);
    HOOK(mod, ScreenToClient);
    HOOK(mod, ClientToScreen);
    HOOK(mod, MapWindowPoints);
    HOOK(mod, GetClientRect);
    HOOK(mod, GetWindowRect);
    HOOK(mod, GetMessagePos);
    HOOK(mod, WindowFromPoint);
    HOOK(mod, GetSystemMetrics);
    HOOK(mod, PeekMessageA);
    HOOK(mod, GetMessageA);
    /* the functions we call ourselves, whatever the modules import */
    HMODULE u = GetModuleHandleA("user32.dll");
#define REAL(fn) if (!real_##fn) real_##fn = (void *)GetProcAddress(u, #fn)
    REAL(SetWindowPos); REAL(MoveWindow); REAL(GetCursorPos); REAL(SetCursorPos); REAL(ClipCursor);
    REAL(ScreenToClient); REAL(ClientToScreen); REAL(MapWindowPoints); REAL(GetClientRect); REAL(GetWindowRect);
    REAL(GetMessagePos); REAL(WindowFromPoint); REAL(GetSystemMetrics); REAL(PeekMessageA); REAL(GetMessageA);
#undef REAL
}
