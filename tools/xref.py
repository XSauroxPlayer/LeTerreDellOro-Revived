"""Find every instruction of sog.exe that references given addresses (memory operands or immediates).

Disassembles each function of decomp/sog/functions.tsv from its start for its size.
Usage: python tools/xref.py <hex address> [<hex address> ...]
"""
import sys
from pathlib import Path

import capstone

sys.path.insert(0, str(Path(__file__).resolve().parent))
from disasm import read  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def functions():
    for line in (ROOT / 'decomp' / 'sog' / 'functions.tsv').read_text().splitlines()[1:]:
        addr, name, size, _ = line.split('\t')
        yield int(addr, 16), name, int(size)


def main():
    targets = {int(a, 16) for a in sys.argv[1:]}
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True
    for start, name, size in functions():
        if size <= 0 or size > 200000:
            continue
        try:
            code = read(start, size)
        except Exception:
            continue
        for ins in md.disasm(code, start):
            hit = False
            for op in ins.operands:
                if op.type == capstone.x86.X86_OP_MEM and op.mem.base == 0 and op.mem.index == 0 \
                        and (op.mem.disp & 0xffffffff) in targets:
                    hit = True
                elif op.type == capstone.x86.X86_OP_IMM and (op.imm & 0xffffffff) in targets:
                    hit = True
            if hit:
                print(f'{ins.address:08x}  {name:14s} {ins.mnemonic} {ins.op_str}')


if __name__ == '__main__':
    main()
