#!/usr/bin/env python3
"""Generate Verilog $readmemh images and instruction listings for Miser 16 CPU.

  python3 tools/miser16hex.py prog.miser16 -o out   writes out_code.hex and out_data.hex
  python3 tools/miser16hex.py prog.miser16 --list   prints address, word and disassembly
  python3 tools/miser16hex.py --dis code.hex        disassembles a code image

Takes the same option flags as miser16asm.py: --mul --no-a --no-carry --io-read --io-wait --no-io-write --pw N --aw N.
Hex files hold one 16-bit word per line in $readmemh format. The data file always has all 2**AW words.
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import miser16asm

NAMES = {}
for _n, _w in miser16asm.WORDS.items():
    if isinstance(_w, int) and _n not in ('q',):
        NAMES.setdefault(_w, _n)
_FN = {(0, 0): 'T', (0, 1): 'N', (0, 2): 'Q', (0, 3): 'N&T', (0, 4): 'N|T', (0, 5): 'N^T', (0, 6): '~T', (0, 7): '0',
       (1, 0): 'N+T', (1, 1): 'N-T', (1, 2): 'N+T+C', (1, 3): 'N-T-!C', (2, 0): 'T>>1', (2, 1): 'T>>1 signed',
       (3, 1): 'N<T', (3, 3): 'N<T unsigned', (3, 5): 'T==0', (3, 7): 'T!=0'}


def dis(ins):
    """One instruction word as text. Words without an assembler name are shown field by field."""
    if ins & 0x8000:
        v = ins & 0x7fff
        return 'lit %d' % (v - 0x8000 if v & 0x4000 else v)
    if ins >> 14 == 0:
        return '%s %d' % (('jmp', 'jz', 'call', 'jna')[(ins >> 12) & 3], ins & 0xfff)
    if ins in NAMES: return NAMES[ins]
    if ins & 0x80 and (ins & ~0x80) in NAMES: return NAMES[ins & ~0x80] + '.ret'
    f = miser16asm.fields(ins)
    s = 'T=' + _FN.get((f['ss'], f['lll']), 'reserved')
    s += ('', ' push', ' N=T', ' pop')[f['dd']]
    m = (f['S'], f['L'])
    if m == (1, 0): s += ' mem[T]=N'
    if m == (0, 1): s += ' load[A++]' if f['a'] else ' load[T]'
    if m == (1, 1): s += (' mulh' if f['P'] else ' mul') if f['a'] else ' A=T'
    if f['P'] and m != (1, 1): s += ' rpop'
    if f['N']: s += ' rpush N'
    if f['r']: s += ' return'
    return s


def listing(prog, labels=None):
    at = {}
    for n, a in (labels or {}).items(): at.setdefault(a, []).append(n)
    out = []
    for a, w in enumerate(prog):
        for n in at.get(a, []): out.append('%s:' % n)
        out.append('%4d  %04x  %s' % (a, w, dis(w)))
    return '\n'.join(out)


if __name__ == '__main__':
    args = sys.argv[1:]
    if not args or args[0] in ('-h', '--help'): sys.exit(__doc__)
    if args[0] == '--dis':
        with open(args[1]) as f: print(listing([int(x, 16) for x in f.read().split()]))
        sys.exit(0)
    opts = miser16asm.opts_from_args(args[1:])
    with open(args[0]) as f: prog, data, labels = miser16asm.assemble(f.read(), opts)
    if '--list' in args: print(listing(prog, labels))
    if '-o' in args:
        base = args[args.index('-o') + 1]
        with open(base + '_code.hex', 'w') as f: f.write('\n'.join('%04x' % w for w in prog) + '\n')
        with open(base + '_data.hex', 'w') as f: f.write('\n'.join('%04x' % data.get(a, 0) for a in range(1 << opts['AW'])) + '\n')
        print('%d instruction words, %d data words set: %s_code.hex %s_data.hex' % (len(prog), len(data), base, base))
