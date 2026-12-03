"""Changes the game's compiled Lua 4.0 scripts: replaces a range of instructions with new ones, keeping the
jumps, the line info and the stack size right. Used by fix_scripts.py and by tests.

Instruction encoding (lopcodes.h): opcode in the low 6 bits; U = the upper 26 bits; S = U - MAXARG_S;
A = the upper 17 bits and B = bits 6..14.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from luadis import HEADER_SIZE, MAXARG_S, OPS, decode, dump_function, load  # noqa: E402

OP = {name: i for i, name in enumerate(OPS)}
JUMPS = {'JMPNE', 'JMPEQ', 'JMPLT', 'JMPLE', 'JMPGT', 'JMPGE', 'JMPT', 'JMPF', 'JMPONT', 'JMPONF', 'JMP',
         'FORPREP', 'FORLOOP', 'LFORPREP', 'LFORLOOP'}


def u(op, arg):
    return OP[op] | (arg << 6)


def s(op, arg):
    return OP[op] | ((arg + MAXARG_S) << 6)


def ab(op, a, b):
    return OP[op] | (b << 6) | (a << 15)


class Script:
    def __init__(self, path):
        self.path = Path(path)
        self.header, self.main = load(path, with_header=True)

    def string(self, text, f=None):
        """The index of a string constant of f (the main function by default), added if missing."""
        f = f or self.main
        if text not in f['strings']:
            f['strings'].append(text)
        return f['strings'].index(text)

    # instructions that use the main function's constants
    def getglobal(self, name):
        return u('GETGLOBAL', self.string(name))

    def pushstring(self, text):
        return u('PUSHSTRING', self.string(text))

    def setglobal(self, name):
        return u('SETGLOBAL', self.string(name))

    def listing(self, start, end, f=None):
        f = f or self.main
        return [decode(f, ins) for ins in f['code'][start:end]]

    def replace(self, start, end, code, stack=0, expect=None, f=None):
        """Replaces instructions start..end-1 with code. Jumps keep their targets (a jump into the replaced range
        is refused); stack is the stack size the new code needs. expect: the listing the range must have."""
        f = f or self.main
        if expect is not None and self.listing(start, end, f) != expect:
            raise ValueError(f'{self.path}: unexpected code at {start}..{end}: {self.listing(start, end, f)}')
        delta = len(code) - (end - start)

        def new_pc(pc):
            if start < pc < end:
                raise ValueError(f'{self.path}: a jump goes into the replaced code ({pc})')
            return pc + delta if pc >= end else pc

        out = []
        for pc, ins in enumerate(f['code']):
            if pc == start:
                out += code
            if start <= pc < end:
                continue
            name, arg = decode(f, ins)
            if name in JUMPS:
                target = pc + 1 + arg
                ins = s(name, new_pc(target) - new_pc(pc) - 1)
            out.append(ins)
        if start == len(f['code']):
            out += code
        f['code'] = out
        # line info: negative entries are line steps, the others are the pc where a line starts
        f['lines'] = [x if x < 0 or x >= 0x7fff0000 else new_pc(x) for x in f['lines']]   # the last is MAX_INT - 2
        f['locals'] = [(n, new_pc(a), new_pc(b)) for n, a, b in f['locals']]
        f['stack'] = max(f['stack'], stack)

    def save(self, path=None):
        Path(path or self.path).write_bytes(self.header + dump_function(self.main))
