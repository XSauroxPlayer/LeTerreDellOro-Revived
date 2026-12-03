/* The mouse. sog.exe reads it with DirectInput in exclusive mode (FUN_00421270): GetDeviceState gives relative
   motion, the game moves its own cursor (short x at 0x591296, y at 0x591294) by 2 * ftol(lX * f), f = the float
   at 0x58069c (1.0), in the same call (FUN_00421a00 -> receivers -> FUN_0040a11e), clamped to the screen.
   With [mouse] mode=absolute (default) the game's cursor follows the Windows cursor instead: the mouse is opened
   non-exclusive (the Windows cursor moves, hidden over the picture by present.c) and every GetDeviceState gets the
   motion that brings the game's cursor under the Windows one. That also makes window mode and any scale work.
   mode=relative keeps the original behaviour.
   In both modes, while the map of a location narrower than the view is on screen (patch.c centres it), the game's
   cursor stays over the location above the panel: the black sides are not part of the world. */
#define CINTERFACE
#define DIRECTINPUT_VERSION 0x0700
#include "dd.h"
#include <dinput.h>
#include <math.h>

#define GAME_STAMP 0x3e8303f0           /* sog.exe 1.022 (Italian edition), the only build known */
static short *const g_cursor_x = (short *)0x591296;
static short *const g_cursor_y = (short *)0x591294;
static const float *const g_speed = (const float *)0x58069c;

static BOOL g_absolute;
static void *g_mouse;                   /* the game's IDirectInputDevice7A for GUID_SysMouse */

static HRESULT (WINAPI *real_DirectInputCreateEx)(HINSTANCE, DWORD, REFIID, void **, IUnknown *);
static HRESULT (WINAPI *real_CreateDeviceEx)(void *, REFGUID, REFIID, void **, IUnknown *);
static HRESULT (WINAPI *real_GetDeviceState)(void *, DWORD, void *);
static HRESULT (WINAPI *real_SetCooperativeLevel)(void *, HWND, DWORD);

static void patch_slot(void *obj, int slot, void *repl, void **orig)
{
    void **vt = *(void ***)obj, **p = &vt[slot];
    if (*p == repl) return;
    DWORD old;
    VirtualProtect(p, sizeof *p, PAGE_READWRITE, &old);
    if (!*orig) *orig = *p;
    *p = repl;
    VirtualProtect(p, sizeof *p, old, &old);
}

/* lX that the game turns into exactly d steps: ftol(lX * f) == d (ftol truncates toward zero) */
static LONG motion_for(int d)
{
    float f = *g_speed;
    if (!(f > 0.01f) || d == 0) return d;
    LONG x = (LONG)lroundf(d / f);
    for (int i = 0; i < 4 && (int)(x * f) != d; i++) x += (int)(x * f) < d ? 1 : -1;
    return x;
}

/* Sets the motion that brings the game's cursor to v. The game moves in steps of 2 pixels: an odd difference is
   put right in its variable first. */
static void steer(DIMOUSESTATE *m, POINT v)
{
    int dx = v.x - *g_cursor_x, dy = v.y - *g_cursor_y;
    if (dx & 1) *g_cursor_x += 1, dx -= 1;
    if (dy & 1) *g_cursor_y += 1, dy -= 1;
    m->lX = motion_for(dx / 2);
    m->lY = motion_for(dy / 2);
}

static HRESULT WINAPI my_GetDeviceState(void *dev, DWORD size, void *data)
{
    HRESULT hr = real_GetDeviceState(dev, size, data);
    if (dev != g_mouse || FAILED(hr) || size < sizeof(DIMOUSESTATE)) return hr;
    DIMOUSESTATE *m = data;
    int left, right, view_h;
    BOOL narrow = patch_map_columns(&left, &right, &view_h);
    POINT v;
    if (g_absolute) {
        if (!present_mouse_virtual(&v)) {   /* the cursor is not over the picture: the game's cursor stays */
            m->lX = m->lY = 0;
            return hr;
        }
    } else {
        /* where the game is going to put its cursor */
        float f = *g_speed;
        v.x = *g_cursor_x + 2 * (int)(m->lX * f);
        v.y = *g_cursor_y + 2 * (int)(m->lY * f);
        if (!narrow || v.y >= view_h || (v.x >= left && v.x <= right)) return hr;
    }
    if (narrow && v.y < view_h) v.x = max(left, min(right, v.x));
    static POINT last;
    if (g_log_level >= 3 && (v.x != last.x || v.y != last.y))
        log_line("mouse: target %ld,%ld, game cursor %d,%d", v.x, v.y, *g_cursor_x, *g_cursor_y);
    last = v;
    steer(m, v);
    return hr;
}

static HRESULT WINAPI my_SetCooperativeLevel(void *dev, HWND hwnd, DWORD flags)
{
    if (dev == g_mouse && (flags & DISCL_EXCLUSIVE)) flags = (flags & ~DISCL_EXCLUSIVE) | DISCL_NONEXCLUSIVE;
    HRESULT hr = real_SetCooperativeLevel(dev, hwnd, flags);
    if (dev == g_mouse) log_debug("mouse SetCooperativeLevel(0x%lx) => 0x%08lx", flags, (unsigned long)hr);
    return hr;
}

static HRESULT WINAPI my_CreateDeviceEx(void *di, REFGUID guid, REFIID iid, void **out, IUnknown *outer)
{
    HRESULT hr = real_CreateDeviceEx(di, guid, iid, out, outer);
    if (SUCCEEDED(hr) && IsEqualGUID(guid, &GUID_SysMouse)) {
        g_mouse = *out;
        /* IDirectInputDevice7A: 9 GetDeviceState, 13 SetCooperativeLevel (the keyboard shares the vtable) */
        patch_slot(g_mouse, 9, my_GetDeviceState, (void **)&real_GetDeviceState);
        if (g_absolute) {
            patch_slot(g_mouse, 13, my_SetCooperativeLevel, (void **)&real_SetCooperativeLevel);
            log_line("mouse: the game's cursor follows the Windows cursor");
        }
    }
    return hr;
}

static HRESULT WINAPI my_DirectInputCreateEx(HINSTANCE inst, DWORD version, REFIID iid, void **out, IUnknown *outer)
{
    HRESULT hr = real_DirectInputCreateEx(inst, version, iid, out, outer);
    if (SUCCEEDED(hr)) patch_slot(*out, 9, my_CreateDeviceEx, (void **)&real_CreateDeviceEx); /* IDirectInput7A::CreateDeviceEx */
    return hr;
}

void input_install_hooks(HMODULE mod, const char *ini)
{
    char buf[16];
    GetPrivateProfileStringA("mouse", "mode", "absolute", buf, sizeof buf, ini);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((BYTE *)mod + ((IMAGE_DOS_HEADER *)mod)->e_lfanew);
    BOOL known = nt->FileHeader.TimeDateStamp == GAME_STAMP;
    g_absolute = lstrcmpiA(buf, "relative") != 0 && known;
    log_line("mouse: %s%s", g_absolute ? "absolute" : "relative (DirectInput, as the original)",
             known ? "" : " (unknown sog.exe build)");
    if (known) hook_iat(mod, "dinput.dll", "DirectInputCreateEx", my_DirectInputCreateEx, (void **)&real_DirectInputCreateEx);
}
