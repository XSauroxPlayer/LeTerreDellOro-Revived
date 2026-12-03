/* The intro movies. sog.exe (FUN_0040ada0) plays AviPath\intro1.avi, intro2.avi ... before it opens its window:
     open "<file>" alias WOOWOOAVI / break WOOWOOAVI on 27 / play WOOWOOAVI fullscreen wait / stop / close
   and stops at the first file missing or the first MCI error. MCI's "fullscreen" mode does not work on Windows
   10/11, so these commands are ours: the movie is decoded with Video for Windows (AVIFile: msvidc32 for the MS
   Video 1 files; intro1.avi is converted from Indeo 4 by tools/build.py), shown scaled by present.c in a window of
   ours, its sound played with waveOut, which is also the clock. Esc, space, Enter or a click skip the movie. */
#include "dd.h"
#include <vfw.h>
#include <stdlib.h>
#include <shlwapi.h>

#define ALIAS "WOOWOOAVI"

static MCIERROR (WINAPI *real_mciSendStringA)(LPCSTR, LPSTR, UINT, HWND);
static char g_file[MAX_PATH];
static BOOL g_enabled = TRUE;

/* ---- the window the movie is shown in ---- */

static volatile BOOL g_skip;

static LRESULT CALLBACK movie_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE || wp == VK_SPACE || wp == VK_RETURN) g_skip = TRUE;
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        g_skip = TRUE;
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(NULL);
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_CLOSE:
        g_skip = TRUE;
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

static HWND movie_window(void)
{
    static ATOM cls;
    HINSTANCE inst = GetModuleHandleA(NULL);
    if (!cls) {
        WNDCLASSA wc = { 0, movie_proc, 0, 0, inst, LoadIconA(inst, MAKEINTRESOURCEA(0x65)), LoadCursorA(NULL, IDC_ARROW),
                         GetStockObject(BLACK_BRUSH), NULL, "SoGMovie" };
        cls = RegisterClassA(&wc);
    }
    /* present.c places it (full screen or window) with the first frame */
    return CreateWindowExA(0, "SoGMovie", "Le terre dell'oro", WS_POPUP, 0, 0, 1, 1, NULL, NULL, inst, NULL);
}

/* ---- playing ---- */

static void pump(void)
{
    MSG m;
    while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
}

typedef struct {
    HWAVEOUT out;
    WAVEHDR hdr;
    BYTE *data;
    DWORD bytes_per_sec;
} Sound;

static BOOL sound_start(PAVISTREAM as, Sound *snd)
{
    LONG fmt_size = 0;
    if (AVIStreamReadFormat(as, 0, NULL, &fmt_size) || fmt_size < (LONG)sizeof(PCMWAVEFORMAT)) return FALSE;
    WAVEFORMATEX *wf = calloc(1, max(fmt_size, (LONG)sizeof(WAVEFORMATEX)));
    LONG bytes = 0, samples = 0;
    LONG start = AVIStreamStart(as), len = AVIStreamLength(as);
    BOOL ok = wf && !AVIStreamReadFormat(as, 0, wf, &fmt_size) && !AVIStreamRead(as, start, len, NULL, 0, &bytes, &samples) &&
              bytes > 0 && (snd->data = malloc(bytes)) != NULL &&
              !AVIStreamRead(as, start, len, snd->data, bytes, &bytes, &samples) &&
              waveOutOpen(&snd->out, WAVE_MAPPER, wf, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR;
    if (ok) {
        snd->bytes_per_sec = wf->nAvgBytesPerSec;
        snd->hdr.lpData = (LPSTR)snd->data;
        snd->hdr.dwBufferLength = bytes;
        waveOutPrepareHeader(snd->out, &snd->hdr, sizeof snd->hdr);
        waveOutWrite(snd->out, &snd->hdr, sizeof snd->hdr);
        log_debug("movie sound: %u Hz, %u channels, %u bits, %ld bytes", wf->nSamplesPerSec, wf->nChannels,
                  wf->wBitsPerSample, bytes);
    } else {
        log_line("movie sound cannot be played");
    }
    free(wf);
    return ok;
}

/* milliseconds played (the sound is the clock) */
static LONG sound_ms(Sound *snd)
{
    MMTIME t = { TIME_BYTES };
    if (waveOutGetPosition(snd->out, &t, sizeof t) || t.wType != TIME_BYTES || !snd->bytes_per_sec) return -1;
    return (LONG)((ULONGLONG)t.u.cb * 1000 / snd->bytes_per_sec);
}

static void sound_stop(Sound *snd)
{
    if (snd->out) {
        waveOutReset(snd->out);
        waveOutUnprepareHeader(snd->out, &snd->hdr, sizeof snd->hdr);
        waveOutClose(snd->out);
    }
    free(snd->data);
    memset(snd, 0, sizeof *snd);
}

/* Converts a decoded DIB (bottom-up or top-down, 24 or 32 bit) into top-down BGRA. */
static BOOL to_bgra(const BITMAPINFOHEADER *bi, DWORD *out, int w, int h)
{
    int bpp = bi->biBitCount / 8;
    if ((bpp != 3 && bpp != 4) || bi->biCompression != BI_RGB || bi->biWidth != w || abs(bi->biHeight) != h) return FALSE;
    const BYTE *bits = (const BYTE *)bi + bi->biSize + bi->biClrUsed * 4;
    int stride = (w * bpp + 3) & ~3;
    for (int y = 0; y < h; y++) {
        const BYTE *src = bits + (size_t)(bi->biHeight > 0 ? h - 1 - y : y) * stride;
        DWORD *dst = out + (size_t)y * w;
        for (int x = 0; x < w; x++, src += bpp) dst[x] = 0xFF000000 | src[2] << 16 | src[1] << 8 | src[0];
    }
    return TRUE;
}

/* Plays g_file; FALSE if it cannot be decoded. */
static BOOL play(void)
{
    PAVISTREAM vs = NULL, as = NULL;
    PGETFRAME gf = NULL;
    DWORD *frame = NULL;
    HWND hwnd = NULL;
    Sound snd = { 0 };
    BOOL ok = FALSE;
    AVIFileInit();
    if (AVIStreamOpenFromFileA(&vs, g_file, streamtypeVIDEO, 0, OF_READ | OF_SHARE_DENY_NONE, NULL)) {
        log_line("movie %s: no video stream", g_file);
        goto done;
    }
    AVISTREAMINFOA info;
    AVIStreamInfoA(vs, &info, sizeof info);
    int w = info.rcFrame.right - info.rcFrame.left, h = info.rcFrame.bottom - info.rcFrame.top;
    BITMAPINFOHEADER want = { sizeof want, w, h, 1, 32, BI_RGB };
    gf = AVIStreamGetFrameOpen(vs, &want);
    if (!gf) {
        want.biBitCount = 24;
        gf = AVIStreamGetFrameOpen(vs, &want);
    }
    if (!gf || w <= 0 || h <= 0 || !(frame = malloc((size_t)w * h * 4))) {
        log_line("movie %s: no decoder for '%.4s' %dx%d", g_file, (char *)&info.fccHandler, w, h);
        goto done;
    }
    LONG first = AVIStreamStart(vs), count = AVIStreamLength(vs);
    LONG total_ms = AVIStreamSampleToTime(vs, first + count);
    log_line("movie %s: '%.4s' %dx%d, %ld frames, %ld ms", g_file, (char *)&info.fccHandler, w, h, count, total_ms);
    ok = TRUE;

    hwnd = movie_window();
    if (!AVIStreamOpenFromFileA(&as, g_file, streamtypeAUDIO, 0, OF_READ | OF_SHARE_DENY_NONE, NULL)) sound_start(as, &snd);
    LARGE_INTEGER freq, t0, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    LONG shown = -1;
    g_skip = FALSE;
    while (!g_skip) {
        pump();
        QueryPerformanceCounter(&now);
        LONG wall = (LONG)((now.QuadPart - t0.QuadPart) * 1000 / freq.QuadPart);
        LONG ms = snd.out ? sound_ms(&snd) : -1;
        if (ms < 0) ms = wall;
        if (ms >= total_ms || wall > total_ms + 3000) break;
        LONG n = AVIStreamTimeToSample(vs, ms);
        if (n < first) n = first;
        if (n != shown && n < first + count) {
            const BITMAPINFOHEADER *bi = AVIStreamGetFrame(gf, n);
            if (bi && to_bgra(bi, frame, w, h)) present_movie_frame(hwnd, frame, w, h);
            shown = n;
        }
        Sleep(2);
    }
    if (g_skip) log_line("movie skipped");
    present_movie_frame(hwnd, NULL, 0, 0);
done:
    sound_stop(&snd);
    if (hwnd) DestroyWindow(hwnd);
    pump();
    free(frame);
    if (gf) AVIStreamGetFrameClose(gf);
    if (as) AVIStreamRelease(as);
    if (vs) AVIStreamRelease(vs);
    AVIFileExit();
    return ok;
}

/* ---- the MCI commands ---- */

static BOOL starts_with(const char *s, const char *prefix) { return !_strnicmp(s, prefix, lstrlenA(prefix)); }

static MCIERROR WINAPI my_mciSendStringA(LPCSTR cmd, LPSTR ret, UINT ret_size, HWND cb)
{
    if (!cmd || !StrStrIA(cmd, ALIAS)) return real_mciSendStringA(cmd, ret, ret_size, cb);
    log_debug("MCI: %s", cmd);
    if (starts_with(cmd, "open ")) {
        const char *a = strchr(cmd, '"'), *b = a ? strchr(a + 1, '"') : NULL;
        if (!b || b - a - 1 >= MAX_PATH) return MCIERR_UNRECOGNIZED_COMMAND;
        lstrcpynA(g_file, a + 1, (int)(b - a));
        if (!g_enabled) return MCIERR_DEVICE_NOT_READY; /* the game then plays no more movies */
        return GetFileAttributesA(g_file) == INVALID_FILE_ATTRIBUTES ? MCIERR_FILE_NOT_FOUND : 0;
    }
    if (starts_with(cmd, "play ")) return play() ? 0 : MCIERR_DEVICE_NOT_READY;
    return 0; /* break, stop, close */
}

void video_install_hooks(HMODULE mod, const char *ini)
{
    g_enabled = GetPrivateProfileIntA("video", "intro", 1, ini) != 0;
    hook_iat(mod, "winmm.dll", "mciSendStringA", my_mciSendStringA, (void **)&real_mciSendStringA);
    if (!real_mciSendStringA) real_mciSendStringA = (void *)GetProcAddress(LoadLibraryA("winmm.dll"), "mciSendStringA");
}
