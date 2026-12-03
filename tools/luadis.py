"""Disassembles the game's Lua 4.0 scripts (Data/scripts/*.cs, Data/dialogs/*.cs) and lists the calls to
the game's functions with their constant arguments.

Usage: python tools/luadis.py <file.cs> [...]           calls, one per line: file:function:pc name(args)
       python tools/luadis.py --code <file.cs>          every instruction
Lua 4.0 (lundump.c, lopcodes.h): 32-bit instructions, opcode in the low 6 bits, U = the upper 26 bits,
S = U - 2^25 + 1, A = the upper 17 bits, B = bits 6..14.
"""
import struct
import sys

OPS = ('END RETURN CALL TAILCALL PUSHNIL POP PUSHINT PUSHSTRING PUSHNUM PUSHNEGNUM PUSHUPVALUE GETLOCAL '
       'GETGLOBAL GETTABLE GETDOTTED GETINDEXED PUSHSELF CREATETABLE SETLOCAL SETGLOBAL SETTABLE SETLIST SETMAP '
       'ADD ADDI SUB MULT DIV POW CONCAT MINUS NOT JMPNE JMPEQ JMPLT JMPLE JMPGT JMPGE JMPT JMPF JMPONT JMPONF '
       'JMP PUSHNILJMP FORPREP FORLOOP LFORPREP LFORLOOP CLOSURE').split()
MAXARG_S = (1 << 25) - 1


class Reader:
    def __init__(self, data):
        self.d, self.p = data, 0

    def take(self, fmt):
        v = struct.unpack_from('<' + fmt, self.d, self.p)
        self.p += struct.calcsize(fmt)
        return v[0] if len(v) == 1 else v

    def string(self):
        n = self.take('I')
        s = self.d[self.p:self.p + n]
        self.p += n
        return s[:-1].decode('cp1252') if n else None


def function(r):
    f = {'source': r.string()}
    f['line'], f['params'], f['vararg'], f['stack'] = r.take('i'), r.take('i'), r.take('B'), r.take('i')
    f['locals'] = [(r.string(), r.take('i'), r.take('i')) for _ in range(r.take('i'))]
    f['lines'] = [r.take('i') for _ in range(r.take('i'))]
    f['strings'] = [r.string() for _ in range(r.take('i'))]
    f['numbers'] = [r.take('d') for _ in range(r.take('i'))]
    f['protos'] = [function(r) for _ in range(r.take('i'))]
    f['code'] = [r.take('I') for _ in range(r.take('i'))]
    return f


HEADER_SIZE = 5 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 8   # endianness, sizes (int, size_t, instruction, bits), test number


def load(path, with_header=False):
    r = Reader(open(path, 'rb').read())
    assert r.d[:5] == b'\x1bLua\x40', path
    r.p = HEADER_SIZE
    f = function(r)
    assert r.p == len(r.d), path
    return (r.d[:HEADER_SIZE], f) if with_header else f


def dump_string(s):
    if s is None:
        return struct.pack('<I', 0)
    b = s.encode('cp1252') + b'\0'
    return struct.pack('<I', len(b)) + b


def dump_function(f):
    """The inverse of function(): f as the bytes of a compiled chunk's function."""
    out = [dump_string(f['source']), struct.pack('<iiBi', f['line'], f['params'], f['vararg'], f['stack'])]
    out.append(struct.pack('<i', len(f['locals'])))
    out += [dump_string(n) + struct.pack('<ii', s, e) for n, s, e in f['locals']]
    out.append(struct.pack('<i', len(f['lines'])) + b''.join(struct.pack('<i', x) for x in f['lines']))
    out.append(struct.pack('<i', len(f['strings'])) + b''.join(dump_string(x) for x in f['strings']))
    out.append(struct.pack('<i', len(f['numbers'])) + b''.join(struct.pack('<d', x) for x in f['numbers']))
    out.append(struct.pack('<i', len(f['protos'])) + b''.join(dump_function(p) for p in f['protos']))
    out.append(struct.pack('<i', len(f['code'])) + b''.join(struct.pack('<I', x) for x in f['code']))
    return b''.join(out)


def decode(f, ins):
    op, u = ins & 0x3f, ins >> 6
    s, a, b = u - MAXARG_S, ins >> 15, (ins >> 6) & 0x1ff
    name = OPS[op] if op < len(OPS) else f'OP{op}'
    if name in ('PUSHSTRING', 'GETGLOBAL', 'SETGLOBAL', 'GETDOTTED', 'PUSHSELF'):
        return name, f['strings'][u]
    if name == 'PUSHNUM':
        return name, f['numbers'][u]
    if name == 'PUSHNEGNUM':
        return name, -f['numbers'][u]
    if name in ('PUSHINT', 'ADDI') or name.startswith('JMP') or name in ('FORPREP', 'FORLOOP', 'LFORPREP', 'LFORLOOP'):
        return name, s
    if name in ('CALL', 'TAILCALL', 'SETTABLE', 'SETLIST', 'CLOSURE'):
        return name, (a, b)
    return name, u


def functions(f, path='main'):
    yield path, f
    for i, p in enumerate(f['protos']):
        yield from functions(p, f'{path}.{i}')


def calls(f):
    """(pc, function name, arguments as text) of every call of a global function. The stack is simulated: the
    active locals at the bottom, then the temporaries; CALL A B calls the function in slot A with the slots
    above it as arguments and leaves B results."""
    temps = []
    for pc, ins in enumerate(f['code']):
        name, arg = decode(f, ins)
        nlocals = sum(1 for _, start, end in f['locals'] if start <= pc < end)
        if name == 'GETGLOBAL':
            temps.append(('fn', arg))
        elif name == 'PUSHSTRING':
            temps.append(('val', repr(arg)))
        elif name in ('PUSHINT', 'PUSHNUM', 'PUSHNEGNUM'):
            temps.append(('val', str(arg)))
        elif name == 'PUSHNIL':
            temps.extend([('val', 'nil')] * arg)
        elif name == 'GETLOCAL':
            local = [n for n, start, end in f['locals'] if start <= pc < end]
            temps.append(('val', local[arg] if arg < len(local) else f'local{arg}'))
        elif name == 'CALL':
            a, results = arg
            i = max(0, a - nlocals)
            if i < len(temps) and temps[i][0] == 'fn':
                yield pc, temps[i][1], [v for _, v in temps[i + 1:]]
            else:
                yield pc, '?', [v for _, v in temps[i:]]
            del temps[i:]
            temps.extend([('val', '<result>')] * (results if results < 255 else 0))
        elif name == 'POP':
            del temps[len(temps) - arg:]
        elif name in ('SETLOCAL', 'SETGLOBAL', 'JMPF', 'JMPT', 'JMPONT', 'JMPONF', 'NOT', 'MINUS'):
            if name in ('NOT', 'MINUS'):
                continue
            if temps:
                temps.pop()
        elif name in ('JMPNE', 'JMPEQ', 'JMPLT', 'JMPLE', 'JMPGT', 'JMPGE', 'ADD', 'SUB', 'MULT', 'DIV', 'POW',
                      'GETTABLE'):
            n = 2 if name.startswith('JMP') else 1
            del temps[len(temps) - n:]
            if not name.startswith('JMP'):
                temps[-1:] = [('val', '<expr>')]
        elif name == 'CONCAT':
            del temps[len(temps) - arg:]
            temps.append(('val', '<concat>'))
        elif name in ('RETURN', 'END'):
            temps.clear()


def main():
    args = sys.argv[1:]
    code = args and args[0] == '--code'
    for path in args[1:] if code else args:
        top = load(path)
        for fname, f in functions(top):
            if code:
                print(f'== {path} {fname}')
                for pc, ins in enumerate(f['code']):
                    print(f'  {pc:4d} %-12s %s' % decode(f, ins))
            else:
                for pc, fn, a in calls(f):
                    print(f'{path}:{fname}:{pc}\t{fn}({", ".join(a)})')


if __name__ == '__main__':
    main()
