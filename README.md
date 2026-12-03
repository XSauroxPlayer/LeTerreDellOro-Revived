# Le terre dell'oro Revived

*[Leggi in italiano](README.it.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![The first village at 1280x720](docs/screenshot.png)

**Le terre dell'oro** (Jonquil Software / Buka Entertainment, 2002), the Italian edition of the role-playing and
trading game *Spells of Gold*, running on Windows 10 and 11 from a folder, in widescreen.

The game expects to be installed (it reads its folder from the registry and gives up without it), draws with
DirectDraw 7 in 16-bit modes, plays its intro movies with MCI in full screen, which Windows 10 and 11 no longer do,
and the first movie uses the Indeo 4 codec, which they cannot decode. This project gives it its own `ddraw.dll`
that takes care of all of that. `sog.exe` and the game data are the original ones; the build converts the first
movie and fixes a bug in five of the game's scripts.

## Play

1. Download `LeTerreDellOro-Revived.zip` from the [Releases](../../releases) page and unzip it.
2. Run `Le terre dell'oro\sog.exe`.

You don't need to install anything or have the CD. The game runs in a borderless full-screen window scaled to your
monitor; Alt+Enter switches to a window and back. Saves go to `Data\save` inside the game folder, so keep it
somewhere you can write to (not Program Files).

For the wide map, choose **1024 x 768** in the game's Options: with this port that option means the resolution
in `sog.ini`, by default 1280 wide with the height of your monitor's shape (1280x720 on a 16:9 screen).

## What it fixes

- **Display.** The new `ddraw.dll` implements the DirectDraw 7 the game uses (16-bit surfaces, palettes,
  clippers) and shows the picture with Direct3D 11 (GDI as a fallback), scaled to the monitor with a sharp filter.
- **Widescreen.** The game's third resolution option (1024x768, used for the map) becomes any size up to
  2560x1020. Locations narrower than the screen are centred between black sides, the control panel is widened and
  the mouse stays over the location. Menus, shops, dialogs and house interiors stay 800x600, as in the original.
- **No installation.** The game's install key (`HKLM\SOFTWARE\Buka\Spells of Gold`) is answered with the game
  folder; nothing is written to the registry.
- **Intro movies.** Played by the DLL itself (Video for Windows, scaled like the game); the first one is
  converted from Indeo 4 to Cinepak when the game folder is built. Esc, space, Enter or a click skip them.
- **Mouse.** The game's cursor follows the Windows cursor, so the pointer speed is Windows' own and window mode
  works at any size (the original exclusive DirectInput mouse is still available).
- **Sound.** Windows reports the sounds of a game that is not in front as lost; the game stopped with "An error
  locking soundbuffer!". The DLL keeps the sound data and restores it.
- **Guild quest bug.** In the last quest of every guild the Great Teacher's first line names the guild master
  who sent you ("#TargetName da #TargetTown mi disse..."), but the script passes a variable that is never set, so
  the name and the town were missing. `tools/fix_scripts.py` corrects the five scripts when the game is built.

## Status

Tested on Windows 11: the intro movies, the menus, the options, a new game, the first village at 1280x720 and
1720x720 (map, scrolling, dialog, inventory, character sheet, game menu, info screen). Not tested yet: combat,
house interiors and back, saving and loading, window mode over a long session, the end of the guild quests.
Reports are welcome.

## Settings

`sog.ini`, next to the game:

| Section | Key | Values (default first) | Effect |
| --- | --- | --- | --- |
| `[display]` | `mode` | `fullscreen`, `window` | fullscreen is a borderless window covering the monitor |
| `[display]` | `resolution` | `auto`, `1024x768`, `WxH` | the map's resolution: `auto` is 1280 wide with the monitor's shape; up to 2560x1020 (e.g. `1720x720` for 21:9) |
| `[display]` | `filter` | `sharp`, `smooth`, `nearest` | scaling: crisp even pixels, bilinear, or plain pixel repetition |
| `[display]` | `integer_scale` | `0`, `1` | scale by whole numbers only (black borders) |
| `[display]` | `renderer` | `gpu`, `gdi` | Direct3D 11, or GDI if the graphics card gives trouble |
| `[mouse]` | `mode` | `absolute`, `relative` | the game's cursor follows the Windows cursor, or the original DirectInput mouse |
| `[mouse]` | `capture` | `1`, `0` | in full screen, keep the cursor inside the picture while the game is in front |
| `[video]` | `intro` | `1`, `0` | play the intro movies |
| `[debug]` | `log` | `1`, `0`, `2` | `ddraw_log.txt`: 0 none, 1 setup and problems, 2 everything |

## Building

Needs Python 3, 7-Zip, ffmpeg and Visual Studio 2022 with C++. The disc is not in this repository: put its
contents in a folder named `Le terre dell'oro` in the repository folder, or pass the folder or a disc image.

```
pwsh -File tools/make_dist.ps1 [-Disc "path\to\disc folder or image"]
```

It runs `build.bat` (the DLL), `tools\build.py` (the game folder, straight from the disc: the installer's
cabinets are unpacked by our own reader, no installer runs), then writes `dist\Le terre dell'oro\` and
`dist\LeTerreDellOro-Revived.zip`. `build.bat` followed by `python tools/build.py --force` makes the test folder
`game\`.

| Path | Contents |
| --- | --- |
| `wrapper\src\` | the `ddraw.dll` sources (C): `ddraw.c`, `surface.c` DirectDraw; `present.c` the window and Direct3D 11 / GDI presentation; `patch.c` widescreen; `input.c` mouse; `sound.c`; `video.c` intro movies; `registry.c` |
| `wrapper\sog.ini` | the default settings |
| `tools\` | `build.py`, `make_dist.ps1`, `is6extract.py` (InstallShield 6 cabinets), `fix_scripts.py` with `luapatch.py` and `luadis.py` (the game's compiled Lua 4.0 scripts), `jtr.py` (text files), `run_test.ps1`, Ghidra export script and disassembly helpers |
| `NOTES.md` | how the game and the port work, and the findings behind each fix |

## Testing

`tools\run_test.ps1` starts the game, clicks and presses keys at given seconds, takes screenshots, closes it and
prints the log. Clicks are in the game's coordinates of the given mode (800x600 by default, the menus):

```
pwsh -File tools/run_test.ps1 -Seconds 60 -Clicks "6:156,250 26:400,300 45:1003,522@1280x720" -Shots "30 50" -Front
```

It refuses to start while `sog.exe` is running. Environment variables read by `ddraw.dll`:

| Variable | Effect |
| --- | --- |
| `SOG_LOG_LEVEL=n` | log level, overrides `[debug] log`; 2 adds screen update statistics every 2 s, 3 mouse details |
| `SOG_LOG=path` | log file instead of `ddraw_log.txt` |
| `SOG_SHOTS=n` | save the shown frame every n seconds in `shots\` |

## License

The code in this repository is under the [MIT License](LICENSE). Le terre dell'oro and its data belong to their
rights holders.

## Support

This project is free. If it is useful to you, you can [buy me a coffee on Ko-fi](https://ko-fi.com/xsauroxplayer).
