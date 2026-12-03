"""Minimal InstallShield 6 cabinet extractor (DATA1.HDR + DATAn.CAB).

Layout follows the unshield project's reader for header version 6.
Usage: python is6extract.py <dir with DATA1.HDR> <output dir>
"""
import hashlib
import struct
import sys
import zlib
from pathlib import Path

FILE_SPLIT, FILE_OBFUSCATED, FILE_COMPRESSED, FILE_INVALID = 1, 2, 4, 8
FD_SIZE = 0x57


def cstr(buf, off):
    return buf[off:buf.index(b"\0", off)].decode("cp1252")


def inflate_chunks(data, expanded_size):
    out, pos = bytearray(), 0
    while len(out) < expanded_size:
        (size,) = struct.unpack_from("<H", data, pos)
        pos += 2
        out += zlib.decompressobj(-15).decompress(data[pos:pos + size])
        pos += size
    return bytes(out)


def extract(src, dst):
    src, dst = Path(src), Path(dst)
    hdr = (src / "DATA1.HDR").read_bytes()
    _, version, _, cdo, _ = struct.unpack_from("<4sIIII", hdr, 0)
    if (version >> 12) & 0xF != 6:
        sys.exit(f"unsupported version {version:#x}")
    fto, = struct.unpack_from("<I", hdr, cdo + 0x0C)
    dir_count, = struct.unpack_from("<I", hdr, cdo + 0x1C)
    file_count, fto2 = struct.unpack_from("<II", hdr, cdo + 0x28)
    table = cdo + fto
    offsets = struct.unpack_from(f"<{dir_count}I", hdr, table)
    dirs = [cstr(hdr, table + o) for o in offsets]

    volumes = {}

    def volume(n):
        if n not in volumes:
            volumes[n] = (src / f"DATA{n}.CAB").read_bytes()
        return volumes[n]

    done = bad = 0
    for i in range(file_count):
        p = table + fto2 + i * FD_SIZE
        flags, exp, comp, data_off = struct.unpack_from("<HQQQ", hdr, p)
        md5 = hdr[p + 26:p + 42]
        name_off, dir_idx = struct.unpack_from("<IH", hdr, p + 58)
        vol, = struct.unpack_from("<H", hdr, p + 85)
        if flags & FILE_INVALID or name_off == 0:
            continue
        if flags & (FILE_SPLIT | FILE_OBFUSCATED):
            print(f"SKIP (flags {flags:#x}) file {i}", file=sys.stderr)
            bad += 1
            continue
        raw = volume(vol)[data_off:data_off + comp]
        data = inflate_chunks(raw, exp) if flags & FILE_COMPRESSED else raw
        rel = Path(dirs[dir_idx].replace("\\", "/")) / cstr(hdr, table + name_off)
        if len(data) != exp or hashlib.md5(data).digest() != md5:
            print(f"MD5/size mismatch: {rel}", file=sys.stderr)
            bad += 1
        out = dst / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data)
        done += 1
    return done, bad


if __name__ == "__main__":
    print("extracted %d files, %d problems" % extract(*sys.argv[1:3]))
