/* Higher and widescreen resolutions, 21:9 included.

   The game's third resolution option (1024x768) is set in two places (FUN_0041152e and FUN_00414a1d: push 0x10;
   push 0x300; push 0x400; ...; call FUN_0040d635), always for the map; menus, shops, dialogs and house interiors
   stay 800x600. The map view is the screen minus the 60-line panel below, and the engine works it out after every
   mode change (FUN_0040d743), so another size can take the option's place: [display] resolution = auto (1280 wide,
   the smallest locations' width, height from the monitor's shape between 720 and 1020: 1280x720 on 16:9 and wider
   screens, 1280x800 on 16:10, 1280x960 on 4:3), WxH, or 1024x768 (the original).

   Locations narrower than the view. worlds.jsr has 281 locations, 1280x960 to 1920x1920 (JSLF header: width,
   height), so a 21:9 view (1720 wide) is wider than many. The engine clamps the camera to [0, location - view];
   with a negative bound the camera sat at a negative x and FUN_00484276 started its loop over the 60-pixel landscape
   columns at a negative index (the other loops clamp at 0): a crash. So:
   - after each of the six camera functions (set, the four steps, the smooth scroll of every frame) the camera of a
     narrower location is put at (location - view) / 2: the location is centred, black at its sides;
   - the column loop of FUN_00484276 starts at column 0 or later (the __ftol of its start goes through ours);
   - input.c keeps the game's cursor over the location while it is over the map (clicks there would give positions
     outside the location);
   - the ground is copied from the camera position, now partly outside the ground surface: surface.c copies the
     part inside and paints the rest black, which also clears the sides every frame;
   - the panel below the map gets more of its side pieces, to the screen's edges (FUN_004d5d74).
   Every other use of the camera position is a screen position or a visibility test, which a negative value does not
   break. The heights need nothing: the smallest location is 960 high and the view is at most 960 (1020 - 60). */
#include "dd.h"
#include <stdlib.h>
#include <stdio.h>

#define GAME_STAMP 0x3e8303f0
static const DWORD sites[] = { 0x4115bb, 0x414a8c }; /* push 0x300 (68 00 03 00 00); push 0x400 (68 00 04 00 00) */

#define MAX_W 2560                      /* 32:9 at 720 lines */
#define MAX_H (960 + 60)                /* the smallest location's height, plus the panel */

/* the game's variables */
#define MAP_W (*(volatile WORD *)0x594254)      /* the location, in pixels (0: none) */
#define MAP_H (*(volatile WORD *)0x594256)
#define VIEW_W (*(volatile WORD *)0x5913b8)     /* the map view: the screen minus the panel */
#define VIEW_H (*(volatile WORD *)0x5913ba)
#define CAM_X (*(volatile float *)0x591280)     /* the camera: the location's point at the view's top left */
#define CAM_Y (*(volatile float *)0x59128c)
#define FTOL 0x50efe0                           /* the CRT's __ftol */

int g_wide_w = 1024, g_wide_h = 768;

static void choose(const char *ini)
{
    char buf[32];
    GetPrivateProfileStringA("display", "resolution", "auto", buf, sizeof buf, ini);
    int w = 0, h = 0;
    if (!lstrcmpiA(buf, "auto")) {
        HMONITOR m = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = { sizeof mi };
        GetMonitorInfoA(m, &mi);
        int mw = mi.rcMonitor.right - mi.rcMonitor.left, mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
        if (mw <= 0 || mh <= 0) mw = 16, mh = 9;
        /* as wide as the smallest locations, so the map fills the picture everywhere; wider (WxH) centres
           those locations between black sides */
        w = 1280;
        h = max(720, min(MAX_H, (int)((LONGLONG)mh * w / mw) & ~1));
    } else if (sscanf(buf, "%dx%d", &w, &h) != 2 || w < 640 || h < 480) {
        log_line("resolution=%s: not WxH of at least 640x480, 1024x768 is used", buf);
        w = 1024, h = 768;
    }
    if (w > MAX_W || h > MAX_H) {
        log_line("resolution=%s: at most %dx%d (the smallest locations are 960 high)", buf, MAX_W, MAX_H);
        w = min(w, MAX_W), h = min(h, MAX_H);
    }
    g_wide_w = w;
    g_wide_h = h;
}

/* ---- locations narrower than the view ---- */

static void center_camera(void)
{
    int mw = MAP_W, mh = MAP_H, vw = VIEW_W, vh = VIEW_H;
    if (mw && mw < vw) CAM_X = (float)((mw - vw) / 2);
    if (mh && mh < vh) CAM_Y = (float)((mh - vh) / 2);
}

/* The six camera functions and the panel's start with push ebp; mov ebp, esp; sub esp, imm8 (6 bytes): a jump to
   ours replaces it, ours runs it from a copy and goes on with the rest. */
static const BYTE cam_prologue[4] = { 0x55, 0x8b, 0xec, 0x83 };
static BYTE *g_tramps;                  /* copies of 16 bytes */

static void *trampoline(DWORD fn, int i)
{
    BYTE *t = g_tramps + i * 16;
    memcpy(t, (void *)fn, 6);
    t[6] = 0xe9;
    *(DWORD *)(t + 7) = (fn + 6) - (DWORD)(t + 11);
    return t;
}

static void jump(DWORD at, void *to)
{
    DWORD old;
    VirtualProtect((void *)at, 6, PAGE_EXECUTE_READWRITE, &old);
    *(BYTE *)at = 0xe9;
    *(DWORD *)(at + 1) = (DWORD)to - (at + 5);
    *(BYTE *)(at + 5) = 0x90;
    VirtualProtect((void *)at, 6, old, &old);
}

static void (__cdecl *real_cam_set)(int x, int y);     /* FUN_0047fba0 */
static void (__cdecl *real_cam_step[4])(int d);        /* FUN_0047fc3e left, fc98 right, fd1c up, fd76 down */
static void (__cdecl *real_cam_update)(void);          /* FUN_0047ff82: the smooth scroll, every frame */

static void __cdecl my_cam_set(int x, int y) { real_cam_set(x, y); center_camera(); }
static void __cdecl my_cam_step0(int d) { real_cam_step[0](d); center_camera(); }
static void __cdecl my_cam_step1(int d) { real_cam_step[1](d); center_camera(); }
static void __cdecl my_cam_step2(int d) { real_cam_step[2](d); center_camera(); }
static void __cdecl my_cam_step3(int d) { real_cam_step[3](d); center_camera(); }
static void __cdecl my_cam_update(void) { real_cam_update(); center_camera(); }

/* The panel below the map (FUN_004d5d74, thiscall on the panel): its middle, then on each side an inner and, on
   screens wider than 800, an outer piece of the side sprite. Wider screens get more outer pieces, to the edges. */
typedef struct { WORD pad[2]; WORD w; } Sized;                 /* FUN_004057b0: the width is the short at +4 */
static int (__fastcall *real_panel)(void *panel, void *edx);
static void (__fastcall *const draw_sprite)(void *sprite, void *edx, int x, int y, void *surface, DWORD flags) =
    (void *)0x41b6c0;

static int __fastcall my_panel(void *panel, void *edx)
{
    int r = real_panel(panel, edx);
    int w = g_dd ? g_dd->width : 0;
    void *side = *(void **)((BYTE *)panel + 8);
    Sized *middle = *(Sized **)((BYTE *)panel + 4), *side_img = side ? *(Sized **)((BYTE *)side + 0x2c) : NULL;
    if (w <= 800 || !middle || !side_img || side_img->w == 0) return r;
    int sw = side_img->w, outer = (w - (middle->w + sw * 2)) / 2, y = VIEW_H - 0x1f;
    for (int x = outer - 2 * sw; x + sw > 0; x -= sw) draw_sprite(side, NULL, x, y, NULL, 0x600);
    for (int x = w - outer + sw; x < w; x += sw) draw_sprite(side, NULL, x, y, NULL, 0x600);
    return r;
}

/* __ftol, but never below 0: the first column FUN_00484276 draws (call at 0x484286, after fld [camera x]) */
static __declspec(naked) void ftol_not_negative(void)
{
    __asm {
        mov eax, FTOL
        call eax
        test eax, eax
        jge done
        xor eax, eax
        xor edx, edx
    done:
        ret
    }
}

static BOOL install_narrow_maps(void)
{
    static const struct { DWORD at; void *mine; void **real; } cams[] = {
        { 0x47fba0, my_cam_set, (void **)&real_cam_set },
        { 0x47fc3e, my_cam_step0, (void **)&real_cam_step[0] },
        { 0x47fc98, my_cam_step1, (void **)&real_cam_step[1] },
        { 0x47fd1c, my_cam_step2, (void **)&real_cam_step[2] },
        { 0x47fd76, my_cam_step3, (void **)&real_cam_step[3] },
        { 0x47ff82, my_cam_update, (void **)&real_cam_update },
        { 0x4d5d74, my_panel, (void **)&real_panel },
    };
    static const BYTE loop_call[11] = { 0xd9, 0x05, 0x80, 0x12, 0x59, 0x00, 0xe8, 0x55, 0xad, 0x08, 0x00 };
    const DWORD loop_at = 0x484280;     /* fld dword ptr [0x591280]; call __ftol */
    for (int i = 0; i < ARRAYSIZE(cams); i++)
        if (memcmp((void *)cams[i].at, cam_prologue, sizeof cam_prologue) || *(BYTE *)(cams[i].at + 4) != 0xec)
            return FALSE;
    if (memcmp((void *)loop_at, loop_call, sizeof loop_call)) return FALSE;
    g_tramps = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_tramps) return FALSE;
    for (int i = 0; i < ARRAYSIZE(cams); i++) {
        *cams[i].real = trampoline(cams[i].at, i);
        jump(cams[i].at, cams[i].mine);
    }
    DWORD old, call = loop_at + 6;
    VirtualProtect((void *)call, 5, PAGE_EXECUTE_READWRITE, &old);
    *(DWORD *)(call + 1) = (DWORD)ftol_not_negative - (call + 5);
    VirtualProtect((void *)call, 5, old, &old);
    return TRUE;
}

BOOL patch_map_columns(int *left, int *right, int *view_h)
{
    int mw = MAP_W, vw = VIEW_W;
    if (!g_tramps || !mw || mw >= vw || !g_dd || g_dd->width != vw) return FALSE;
    *left = -(int)CAM_X;
    *right = *left + mw - 1;
    *view_h = VIEW_H;
    return TRUE;
}

void patch_install(HMODULE mod, const char *ini)
{
    choose(ini);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((BYTE *)mod + ((IMAGE_DOS_HEADER *)mod)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != GAME_STAMP) {
        log_line("unknown sog.exe build: the third resolution stays 1024x768");
        g_wide_w = 1024, g_wide_h = 768;
        return;
    }
    if (g_wide_w == 1024 && g_wide_h == 768) return;
    static const BYTE orig[10] = { 0x68, 0x00, 0x03, 0x00, 0x00, 0x68, 0x00, 0x04, 0x00, 0x00 };
    for (int i = 0; i < ARRAYSIZE(sites); i++)
        if (memcmp((void *)sites[i], orig, sizeof orig)) {
            log_line("resolution patch: unexpected bytes at %08lx, the third resolution stays 1024x768", sites[i]);
            g_wide_w = 1024, g_wide_h = 768;
            return;
        }
    if (!install_narrow_maps()) {   /* checks its code before changing it */
        log_line("resolution patch: unexpected camera code, the third resolution stays 1024x768");
        g_wide_w = 1024, g_wide_h = 768;
        return;
    }
    for (int i = 0; i < ARRAYSIZE(sites); i++) {
        BYTE *p = (BYTE *)sites[i];
        DWORD old;
        VirtualProtect(p, 10, PAGE_EXECUTE_READWRITE, &old);
        *(DWORD *)(p + 1) = (DWORD)g_wide_h;
        *(DWORD *)(p + 6) = (DWORD)g_wide_w;
        VirtualProtect(p, 10, old, &old);
    }
    FlushInstructionCache(GetCurrentProcess(), NULL, 0);
    log_line("third resolution option: %dx%d instead of 1024x768", g_wide_w, g_wide_h);
}
