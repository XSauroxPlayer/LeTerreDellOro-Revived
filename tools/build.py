"""Builds the playable game folder straight from the original CD (Le terre dell'oro, Italian Spells of Gold):
no installer, no mounting.

    python tools/build.py [--disc DISC] [--out game] [--force]

DISC is the CD's contents as a folder (it holds data1.hdr) or an image (.iso, .bin, ...: read with 7-Zip);
default: "Le terre dell'oro" next to tools/. The folder gets sog.exe and Data from the installer's cabinets,
the music and the movies from the disc (the cabinets' copies are broken), the first intro converted from Indeo 4
(no decoder on Windows 10/11) to Cinepak with ffmpeg, our ddraw.dll (build it first with build.bat) and sog.ini,
then the fixes of the game's scripts (fix_scripts.py). Temporary files go to scratch/build.
"""
import argparse
import shutil
import struct
import subprocess
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import fix_scripts  # noqa: E402
from is6extract import extract  # noqa: E402

PE_STAMP = 0x3e8303f0           # sog.exe 1.022, the build the wrapper knows
SEVEN_ZIP = (shutil.which('7z'), r'C:\Program Files\7-Zip\7z.exe', r'C:\Program Files (x86)\7-Zip\7z.exe')
DLL = ROOT / 'wrapper' / 'build' / 'ddraw' / 'Release' / 'ddraw.dll'
KEEP = ('sog.ini', 'Data/save', 'Data/Avi/Intro1.avi')   # kept by --force


def find_file(folder, name):
    """folder/name without regard to case (the disc mixes Music and music)."""
    for p in folder.iterdir():
        if p.name.lower() == name.lower():
            return p
    return None


def disc_folder(disc, tmp):
    if disc.is_dir():
        return disc
    seven = next((p for p in SEVEN_ZIP if p and Path(p).exists()), None)
    if not seven:
        sys.exit('7-Zip is needed to read a disc image (or give the disc as a folder)')
    out = tmp / 'disc'
    shutil.rmtree(out, ignore_errors=True)
    subprocess.run([seven, 'x', '-y', f'-o{out}', str(disc)], check=True, stdout=subprocess.DEVNULL)
    return out


def pe_stamp(exe):
    d = exe.read_bytes()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    return struct.unpack_from('<I', d, pe + 8)[0]


def avi_codec(path):
    """The FourCC of the video stream's handler (strh fccHandler)."""
    d = path.read_bytes()[:4096]
    i = d.find(b'strh')
    return d[i + 12:i + 16].decode('latin-1').lower() if i >= 0 and d[i + 8:i + 12] == b'vids' else ''


def copy_tree(src, dst):
    """Copies src into dst, matching existing names without regard to case."""
    dst.mkdir(parents=True, exist_ok=True)
    for p in src.iterdir():
        target = find_file(dst, p.name) or dst / p.name
        if p.is_dir():
            copy_tree(p, target)
        else:
            shutil.copyfile(p, target)


def convert_intro(avi, tmp):
    if avi_codec(avi) != 'iv41':
        return 'already converted' if avi_codec(avi) == 'cvid' else 'kept'
    ffmpeg = shutil.which('ffmpeg')
    if not ffmpeg:
        print('  ffmpeg not found: the first intro stays Indeo 4 and will not play')
        return 'not converted'
    out = tmp / avi.name
    print('  converting the first intro to Cinepak (a few minutes)...')
    subprocess.run([ffmpeg, '-v', 'error', '-y', '-i', str(avi), '-c:v', 'cinepak', '-c:a', 'copy', str(out)],
                   check=True)
    shutil.move(out, avi)
    return 'converted to Cinepak'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--disc', type=Path, default=ROOT / "Le terre dell'oro")
    ap.add_argument('--out', type=Path, default=ROOT / 'game')
    ap.add_argument('--force', action='store_true', help='replace an existing output folder')
    a = ap.parse_args()

    if not a.disc.exists():
        sys.exit(f'disc not found: {a.disc} (give --disc)')
    if not DLL.exists():
        sys.exit(f'{DLL} is missing: run build.bat first')
    tmp = ROOT / 'scratch' / 'build'
    keep = tmp / 'keep'
    shutil.rmtree(keep, ignore_errors=True)
    keep.mkdir(parents=True)
    if a.out.exists():
        if not a.force:
            sys.exit(f'{a.out} exists: give --force to rebuild it (saves, sog.ini and the converted intro are kept)')
        for rel in KEEP:
            if (a.out / rel).exists():
                (keep / rel).parent.mkdir(parents=True, exist_ok=True)
                shutil.move(a.out / rel, keep / rel)
        shutil.rmtree(a.out)

    disc = disc_folder(a.disc, tmp)
    if not find_file(disc, 'data1.hdr'):
        sys.exit(f'{disc} has no data1.hdr: not the Le terre dell\'oro disc')

    print('extracting the installer cabinets...')
    cab = tmp / 'cab'
    shutil.rmtree(cab, ignore_errors=True)
    done, bad = extract(disc, cab)
    print(f'  {done} files, {bad} problems')
    exe = cab / 'sog.exe'
    if not exe.exists() or pe_stamp(exe) != PE_STAMP:
        sys.exit('sog.exe is missing or is not version 1.022 (the build this port supports)')

    print(f'building {a.out}...')
    a.out.mkdir(parents=True)
    shutil.copyfile(exe, a.out / 'sog.exe')
    shutil.copytree(cab / 'Data', a.out / 'Data')
    data = find_file(disc, 'Data')
    for name in ('music', 'Avi'):   # the cabinets hold broken copies (every file the same 958 KB)
        src = find_file(data, name)
        copy_tree(src, find_file(a.out / 'Data', name) or a.out / 'Data' / name)
    shutil.copyfile(DLL, a.out / 'ddraw.dll')
    shutil.copyfile(ROOT / 'wrapper' / 'sog.ini', a.out / 'sog.ini')
    for rel in KEEP:                # what the previous folder had: the user's files, the intro already converted
        if (keep / rel).exists():
            if (a.out / rel).is_dir():
                shutil.rmtree(a.out / rel)
            shutil.move(keep / rel, a.out / rel)
    print(f"  first intro: {convert_intro(find_file(find_file(a.out / 'Data', 'Avi'), 'Intro1.avi'), tmp)}")

    print('fixing the game\'s scripts...')
    for guild in fix_scripts.GUILDS:
        path = a.out / 'Data' / 'guilds' / f'{guild}_plot02_dlg.cs'
        print(f'  {path.name}: {fix_scripts.fix_guild_plot02(path, guild)}')
    shutil.rmtree(cab)
    print('done: run sog.exe in', a.out)


if __name__ == '__main__':
    main()
