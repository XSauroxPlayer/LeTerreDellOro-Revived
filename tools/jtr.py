"""Reads a JSTR text file of the game (Data/text/*.jtr): prints id, key and text of every entry.

Format (FUN_004e2acf): "JSTR", u32 offset of the index; the index: u16 count, then per entry u16 id, u32 offset of
its text, key (u16 length + bytes); a text is u16 length + bytes.
Usage: python tools/jtr.py <file.jtr>
"""
import struct
import sys


def entries(path):
    d = open(path, 'rb').read()
    assert d[:4] == b'JSTR', path
    pos = struct.unpack_from('<I', d, 4)[0]
    count = struct.unpack_from('<H', d, pos)[0]
    pos += 2
    for _ in range(count):
        ident, off = struct.unpack_from('<HI', d, pos)
        pos += 6
        n = struct.unpack_from('<H', d, pos)[0]
        key = d[pos + 2:pos + 2 + n].decode('cp1252')
        pos += 2 + n
        tn = struct.unpack_from('<H', d, off)[0]
        yield ident, key, d[off + 2:off + 2 + tn].decode('cp1252')


if __name__ == '__main__':
    for ident, key, text in entries(sys.argv[1]):
        print(f'{ident}\t{key}\t{text}')
