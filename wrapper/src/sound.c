/* DirectSound, as the game uses it: sog.exe imports DirectSoundCreate (DSOUND ordinal 1); the system DirectSound
   does the work.

   One fix. Windows' DirectSound reports the buffers of a program whose window is not in front as lost: Lock and
   Restore fail with DSERR_BUFFERLOST (seen even with DSBCAPS_GLOBALFOCUS) until the program gets the focus. The
   game fills every sound right after creating it and stops with "An error locking soundbuffer!" when that fails
   (it happened at start-up when the window got the focus a moment late). So a Lock that fails that way hands the
   game a copy of the buffer in memory; the copy goes into the real buffer as soon as DirectSound allows it again
   (the next Lock, Play or SetCurrentPosition of that buffer). Play, SetCurrentPosition, SetVolume, SetPan and
   SetFrequency of a lost buffer answer DS_OK (the game shows an error for each failure): the sound is silent until
   the game is in front again, as Windows XP muted the sounds of a program in the background. */
#define CINTERFACE
#define COBJMACROS
#include "dd.h"
#include <mmreg.h>
#include <dsound.h>
#include <stdlib.h>

typedef IDirectSoundBuffer Buf;

static HRESULT (WINAPI *real_DirectSoundCreate)(const GUID *, IDirectSound **, IUnknown *);
static HRESULT (WINAPI *real_CreateSoundBuffer)(IDirectSound *, const DSBUFFERDESC *, Buf **, IUnknown *);
static HRESULT (WINAPI *real_DuplicateSoundBuffer)(IDirectSound *, Buf *, Buf **);
static ULONG (WINAPI *real_Release)(Buf *);
static HRESULT (WINAPI *real_Lock)(Buf *, DWORD, DWORD, void **, DWORD *, void **, DWORD *, DWORD);
static HRESULT (WINAPI *real_Unlock)(Buf *, void *, DWORD, void *, DWORD);
static HRESULT (WINAPI *real_Play)(Buf *, DWORD, DWORD, DWORD);
static HRESULT (WINAPI *real_SetCurrentPosition)(Buf *, DWORD);
static HRESULT (WINAPI *real_SetVolume)(Buf *, LONG);
static HRESULT (WINAPI *real_SetPan)(Buf *, LONG);
static HRESULT (WINAPI *real_SetFrequency)(Buf *, DWORD);

/* a lost buffer is not an error the game should see */
static HRESULT not_lost(HRESULT hr) { return hr == DSERR_BUFFERLOST ? DS_OK : hr; }

/* buffers whose data waits in a copy of ours */
typedef struct { Buf *buf; BYTE *copy; DWORD size; } Pending;
static Pending g_pending[256];
static CRITICAL_SECTION g_lock;

static Pending *pending_of(Buf *b)
{
    for (int i = 0; i < ARRAYSIZE(g_pending); i++)
        if (g_pending[i].buf == b) return &g_pending[i];
    return NULL;
}

static void pending_drop(Pending *p)
{
    free(p->copy);
    memset(p, 0, sizeof *p);
}

/* Copies the waiting data into the real buffer, if DirectSound lets us now. */
static void flush(Buf *b)
{
    EnterCriticalSection(&g_lock);
    Pending *p = pending_of(b);
    if (p) {
        void *a1, *a2;
        DWORD n1, n2;
        IDirectSoundBuffer_Restore(b);
        if (SUCCEEDED(real_Lock(b, 0, p->size, &a1, &n1, &a2, &n2, 0))) {
            memcpy(a1, p->copy, min(n1, p->size));
            real_Unlock(b, a1, n1, a2, n2);
            log_debug("sound buffer %p: its data is in it now", b);
            pending_drop(p);
        }
    }
    LeaveCriticalSection(&g_lock);
}

static void patch_vtbl(void **slot, void *repl, void **orig)
{
    DWORD old;
    if (*slot == repl) return;
    VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old);
    if (!*orig) *orig = *slot;
    *slot = repl;
    VirtualProtect(slot, sizeof *slot, old, &old);
}

static HRESULT WINAPI my_Lock(Buf *b, DWORD off, DWORD bytes, void **p1, DWORD *n1, void **p2, DWORD *n2, DWORD flags)
{
    flush(b);
    HRESULT hr = real_Lock(b, off, bytes, p1, n1, p2, n2, flags);
    if (hr != DSERR_BUFFERLOST) return hr;
    DSBCAPS caps = { sizeof caps };
    IDirectSoundBuffer_GetCaps(b, &caps);
    if (flags & DSBLOCK_ENTIREBUFFER) off = 0, bytes = caps.dwBufferBytes;
    if (off >= caps.dwBufferBytes || bytes == 0 || bytes > caps.dwBufferBytes) return hr;
    EnterCriticalSection(&g_lock);
    Pending *p = pending_of(b);
    if (!p && (p = pending_of(NULL)) != NULL) {
        p->copy = calloc(1, caps.dwBufferBytes);
        p->size = caps.dwBufferBytes;
        p->buf = p->copy ? b : NULL;
        if (!p->copy) p = NULL;
    }
    if (p) {
        /* the part from off to the end, then the part wrapping round to the start */
        DWORD first = min(bytes, p->size - off);
        *p1 = p->copy + off;
        *n1 = first;
        if (p2) *p2 = bytes > first ? p->copy : NULL;
        if (n2) *n2 = bytes > first ? bytes - first : 0;
        hr = DS_OK;
        log_once("sound buffers are lost while the game is not in front: their data waits in memory");
    }
    LeaveCriticalSection(&g_lock);
    return hr;
}

static HRESULT WINAPI my_Unlock(Buf *b, void *a1, DWORD n1, void *a2, DWORD n2)
{
    EnterCriticalSection(&g_lock);
    Pending *p = pending_of(b);
    BOOL ours = p && (BYTE *)a1 >= p->copy && (BYTE *)a1 < p->copy + p->size;
    LeaveCriticalSection(&g_lock);
    if (ours) {
        flush(b);
        return DS_OK;
    }
    return real_Unlock(b, a1, n1, a2, n2);
}

static HRESULT WINAPI my_Play(Buf *b, DWORD r, DWORD prio, DWORD flags)
{
    flush(b);
    return not_lost(real_Play(b, r, prio, flags));
}

static HRESULT WINAPI my_SetCurrentPosition(Buf *b, DWORD pos)
{
    flush(b);
    return not_lost(real_SetCurrentPosition(b, pos));
}

static HRESULT WINAPI my_SetVolume(Buf *b, LONG v) { return not_lost(real_SetVolume(b, v)); }
static HRESULT WINAPI my_SetPan(Buf *b, LONG v) { return not_lost(real_SetPan(b, v)); }
static HRESULT WINAPI my_SetFrequency(Buf *b, DWORD v) { return not_lost(real_SetFrequency(b, v)); }

static ULONG WINAPI my_Release(Buf *b)
{
    ULONG r = real_Release(b);
    if (r == 0) {
        EnterCriticalSection(&g_lock);
        Pending *p = pending_of(b);
        if (p) pending_drop(p);
        LeaveCriticalSection(&g_lock);
    }
    return r;
}

/* every IDirectSoundBuffer shares one vtable: patched once */
static void hook_buffer(Buf *b)
{
    IDirectSoundBufferVtbl *v = b->lpVtbl;
    patch_vtbl((void **)&v->Release, my_Release, (void **)&real_Release);
    patch_vtbl((void **)&v->Lock, my_Lock, (void **)&real_Lock);
    patch_vtbl((void **)&v->Unlock, my_Unlock, (void **)&real_Unlock);
    patch_vtbl((void **)&v->Play, my_Play, (void **)&real_Play);
    patch_vtbl((void **)&v->SetCurrentPosition, my_SetCurrentPosition, (void **)&real_SetCurrentPosition);
    patch_vtbl((void **)&v->SetVolume, my_SetVolume, (void **)&real_SetVolume);
    patch_vtbl((void **)&v->SetPan, my_SetPan, (void **)&real_SetPan);
    patch_vtbl((void **)&v->SetFrequency, my_SetFrequency, (void **)&real_SetFrequency);
}

static HRESULT WINAPI my_CreateSoundBuffer(IDirectSound *ds, const DSBUFFERDESC *d, Buf **out, IUnknown *outer)
{
    HRESULT hr = real_CreateSoundBuffer(ds, d, out, outer);
    const WAVEFORMATEX *wf = d->lpwfxFormat;
    if (FAILED(hr) || g_log_level >= 3)
        log_line("CreateSoundBuffer(flags 0x%lx, %lu bytes, format %u %lu Hz %u ch %u bit) => 0x%08lx", d->dwFlags,
                 d->dwBufferBytes, wf ? wf->wFormatTag : 0, wf ? wf->nSamplesPerSec : 0, wf ? wf->nChannels : 0,
                 wf ? wf->wBitsPerSample : 0, (unsigned long)hr);
    if (SUCCEEDED(hr) && *out) hook_buffer(*out);
    return hr;
}

/* A duplicate shares the original's memory: the original's waiting data must be in it first. */
static HRESULT WINAPI my_DuplicateSoundBuffer(IDirectSound *ds, Buf *orig, Buf **out)
{
    flush(orig);
    return real_DuplicateSoundBuffer(ds, orig, out);
}

static HRESULT WINAPI my_DirectSoundCreate(const GUID *guid, IDirectSound **out, IUnknown *outer)
{
    HRESULT hr = real_DirectSoundCreate(guid, out, outer);
    log_line("DirectSoundCreate => 0x%08lx", (unsigned long)hr);
    if (SUCCEEDED(hr) && *out) {
        patch_vtbl((void **)&(*out)->lpVtbl->CreateSoundBuffer, my_CreateSoundBuffer, (void **)&real_CreateSoundBuffer);
        patch_vtbl((void **)&(*out)->lpVtbl->DuplicateSoundBuffer, my_DuplicateSoundBuffer, (void **)&real_DuplicateSoundBuffer);
    }
    return hr;
}

void sound_install_hooks(HMODULE mod)
{
    InitializeCriticalSection(&g_lock);
    hook_iat_ordinal(mod, "dsound.dll", 1, my_DirectSoundCreate, (void **)&real_DirectSoundCreate);
}
