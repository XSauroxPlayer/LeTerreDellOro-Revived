/* The game's install key, HKLM\SOFTWARE\Buka\Spells of Gold, answered with the game folder, so nothing has to be
   installed (sog.exe FUN_0040b8f8 reads it at start-up and gives up without it):
     AppPath   = the game folder (the game enters AppPath\data)
     SoundPath = <game>\Data\Music (music files: SoundPath\action_1.wav ...)
     AviPath   = <game>\Data\Avi (intro movies: AviPath\intro1.avi ...)
   Only sog.exe's imports are hooked: every other key still goes to the Windows registry. */
#include "dd.h"

#define GAME_KEY ((HKEY)(ULONG_PTR)0x534f4730u) /* a handle value of ours, never a real one */

static char g_dir[MAX_PATH];

static LSTATUS (WINAPI *real_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LSTATUS (WINAPI *real_RegQueryValueExA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static LSTATUS (WINAPI *real_RegCloseKey)(HKEY);

static LSTATUS WINAPI my_RegOpenKeyExA(HKEY root, LPCSTR path, DWORD opts, REGSAM sam, PHKEY out)
{
    if (path && !lstrcmpiA(path, "SOFTWARE\\Buka\\Spells of Gold")) {
        log_debug("RegOpenKeyExA %s: the game folder", path);
        *out = GAME_KEY;
        return ERROR_SUCCESS;
    }
    return real_RegOpenKeyExA(root, path, opts, sam, out);
}

static LSTATUS WINAPI my_RegQueryValueExA(HKEY key, LPCSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size)
{
    if (key != GAME_KEY) return real_RegQueryValueExA(key, name, reserved, type, data, size);
    char value[MAX_PATH + 16];
    if (!lstrcmpiA(name, "AppPath")) lstrcpyA(value, g_dir);
    else if (!lstrcmpiA(name, "SoundPath")) wsprintfA(value, "%s\\Data\\Music", g_dir);
    else if (!lstrcmpiA(name, "AviPath")) wsprintfA(value, "%s\\Data\\Avi", g_dir);
    else {
        log_line("RegQueryValueExA %s: unknown value of the game key", name);
        return ERROR_FILE_NOT_FOUND;
    }
    DWORD need = lstrlenA(value) + 1;
    if (type) *type = REG_SZ;
    if (!size) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    if (data && *size < need) {
        *size = need;
        return ERROR_MORE_DATA;
    }
    *size = need;
    if (data) memcpy(data, value, need);
    log_debug("RegQueryValueExA %s = %s", name, value);
    return ERROR_SUCCESS;
}

static LSTATUS WINAPI my_RegCloseKey(HKEY key)
{
    return key == GAME_KEY ? ERROR_SUCCESS : real_RegCloseKey(key);
}

void registry_install_hooks(HMODULE mod, const char *game_dir)
{
    lstrcpynA(g_dir, game_dir, MAX_PATH);
    hook_iat(mod, "advapi32.dll", "RegOpenKeyExA", my_RegOpenKeyExA, (void **)&real_RegOpenKeyExA);
    hook_iat(mod, "advapi32.dll", "RegQueryValueExA", my_RegQueryValueExA, (void **)&real_RegQueryValueExA);
    hook_iat(mod, "advapi32.dll", "RegCloseKey", my_RegCloseKey, (void **)&real_RegCloseKey);
}
