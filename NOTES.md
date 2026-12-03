# Notes: Le terre dell'oro (Spells of Gold), Italian edition

How the game works and what the port changes. Addresses are of `sog.exe` 1.022 (PE time stamp `0x3e8303f0`,
the only build on the Italian disc); function names are Ghidra's (`FUN_<address>`).

## The disc

- InstallShield 6 installer: `data1.hdr` + `data1.cab`, `data2.cab`. `tools/is6extract.py` reads them (header
  version 6, zlib chunks, MD5 check). The cabinets hold `sog.exe` and `Data\`, but their copies of the music
  (`Data\Music\*.wav`) and of the movies (`Data\Avi\*.avi`) are broken (every file 980903 bytes, MD5 mismatch);
  the real files are in the disc's own `Data\music` and `Data\Avi`.
- No CD check: once installed the game reads nothing from the disc.
- Intro movies: `Intro1.avi` is Indeo 4 (`IV41`, no decoder on Windows 10/11), `intro2.avi` and `intro3.avi`
  are MS Video 1 (`CRAM`). `tools/build.py` converts the first with `ffmpeg -c:v cinepak -c:a copy` (close to
  the original; MS Video 1 was blocky).

## Start-up

- `FUN_0040b8f8` reads `HKLM\SOFTWARE\Buka\Spells of Gold`: `AppPath` (the game enters `AppPath\data`),
  `SoundPath` (the music), `AviPath` (the movies); without the key it gives up. `registry.c` answers these
  queries of `sog.exe` with the game folder and never writes the registry.
- Saves: `Data\save`; settings: `Data\setup.dat`.
- `FUN_0040ada0` plays `AviPath\intro1.avi`, `intro2.avi`... with MCI (`open ... alias WOOWOOAVI`, `play
  WOOWOOAVI fullscreen wait`) before the game window exists, stopping at the first missing file or MCI error.
  MCI's full-screen AVI mode does not work on Windows 10/11; `video.c` answers those MCI commands itself:
  AVIFile decodes, `present.c` shows the frames, waveOut plays the sound and is the clock.

## Display

- DirectDraw 7, 16-bit: 640x480 while loading, 800x600 for menus, shops, dialogs and house interiors, and the
  resolution option (640x480, 800x600 or 1024x768) for the map. `ddraw.c`/`surface.c` keep every surface in system
  memory (DIB sections, so GetDC works); `present.c` converts the primary surface and shows it from its own thread
  with Direct3D 11 (or GDI), scaled, with the user32 window queries answered in the game's coordinates.
- Widescreen (`patch.c`): the 1024x768 option is pushed in two places (`0x4115bb`, `0x414a8c`: `push 0x300;
  push 0x400`); the engine derives the map view from the mode (`FUN_0040d743`: view = screen minus the 60-line
  panel), so another size works. Variables: location size `0x594254`/`0x594256` (words), view
  `0x5913b8`/`0x5913ba`, camera floats `0x591280` (x) and `0x59128c` (y), game cursor shorts `0x591296` (x) and
  `0x591294` (y).
- Locations (`worlds.jsr`, 281 `JSLF` blocks, width and height at +6) go from 1280x960 to 1920x1920. A view wider
  than the location made the camera negative and `FUN_00484276` index its 60-pixel landscape columns below 0: a
  crash. The port centres the camera after the six camera functions (`0x47fba0` set, `0x47fc3e`/`fc98`/`fd1c`/
  `fd76` steps, `0x47ff82` smooth scroll), makes that loop's start non-negative (its `__ftol` call), keeps the
  cursor over the location, copies the in-bounds part of the ground blit and paints the rest black, and widens
  the panel (`FUN_004d5d74`).

## Input and sound

- Mouse: DirectInput 7, exclusive, relative. The game moves its cursor by `2 * ftol(lX * f)` (`f` at
  `0x58069c`). `input.c`, in absolute mode, opens the mouse non-exclusive and gives every `GetDeviceState` the
  motion that brings the game's cursor under the Windows cursor.
- DirectSound: Windows reports the buffers of a program not in front as lost (`DSERR_BUFFERLOST` from Lock and
  Restore); the game fills each sound right after creating it and stopped with "An error locking soundbuffer!".
  `sound.c` keeps a copy of each buffer's data, answers `DS_OK` and refills lost buffers before they play.

## Scripts

- `Data\scripts\*.cs`, `Data\dialogs\*.cs`, `Data\guilds\*.cs`: compiled Lua 4.0 (`1b 4c 75 61 40`, sources
  were `D:\Jonquil\___SOG___\Scripts\...`). `tools/luadis.py` disassembles them and lists the calls of the game's
  functions; `tools/luapatch.py` rewrites them (jumps, line info, stack size kept right). In this build the line
  info ends with `INT_MAX - 2`. The game functions are registered in `FUN_00509b30` (story) and `FUN_0050cff0`
  (dialogs); a dialog script gets the globals `Init`, `Stage` and `Answer` only.
- Text files (`Data\text\*.jtr`, JSTR; `*.jdr`, JSDG): `"JSTR"`, u32 index offset; index = u16 count, then per
  entry u16 id, u32 text offset, u16 key length + key; texts are u16 length + cp1252. `tools/jtr.py` reads them.
- Placeholders in quest texts: `#TargetName/Town/World`, `#GiverName/Town/World`, `#Money`, `#ItemName`,
  `#GoodName`, `#NumCells`, `#GoodQuantity`, `#HeroTitle`. Names come from `LocParams.jtr`, towns and worlds from
  `MapNames.jtr` (worlds at 101..129 and 195); an id of 0 leaves the placeholder empty.
- Journal entries (`AddStoryJournalRecord(node, key, text, target alias, giver alias)`, `FUN_0050ad4f`) copy the
  name, town and world ids of the two story-node aliases when the entry is written. Checked: every alias used by
  an entry exists in its node, and each entry is written before its person is removed.
- **Bug fixed** (`tools/fix_scripts.py`): `<guild>_plot02_dlg.cs` (tg, dwg, dmg, wmg, wwg), stage 1, called
  `SetDialogTargetPerson(TG_Giver)` with `TG_Giver` a global nobody sets: the guild master exists only as the
  story-node alias `TG_Giver` (set in `plot01` with `GetDialogPersonID`). `SetDialogTargetPerson` (`FUN_0050d5cc`)
  takes the number as a person pointer and copies the person from it, here from address 0. The fix calls
  `SetDialogTargetPerson(GetNodePersonID('TG_PLOT', 'TG_Giver'))`, as `plot07` already does. The same chain
  (`GetDialogPersonID` → alias → `GetNodePersonID` → `SetDialogTargetPerson`) was tested in game: the town and the
  world appear.
- `q2_i_dlg05.cs` calls `AlliasNodePerson` (misspelt, not registered), but no script ever activates that dialog.

## Tools

| Tool | Use |
| --- | --- |
| `tools/build.py` | the game folder from the disc (folder or image) |
| `tools/make_dist.ps1` | the release zip |
| `tools/run_test.ps1` | automated runs: clicks, keys, screenshots, log |
| `tools/disasm.py`, `tools/xref.py` | Capstone disassembly of `decomp/sog.exe`, references to addresses |
| `tools/ghidra/` | headless export (`decomp/sog/all.c`, `functions.tsv`, `strings.tsv`) |
| `tools/is6extract.py`, `tools/jtr.py`, `tools/luadis.py`, `tools/luapatch.py`, `tools/fix_scripts.py` | data formats above |
