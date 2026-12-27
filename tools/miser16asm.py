#!/usr/bin/env python3
"""Miser 16 CPU assembler and instruction-set simulator for ISA 1.0.

  python3 tools/miser16asm.py examples/asm/b_sum.miser16
  python3 tools/miser16asm.py prog.miser16 [--no-a] [--no-carry] [--mul] [--pw N] [--aw N]

The assembler checks reserved encodings, operand hazards and program size.
The simulator stops on a jump to itself or after 100,000 cycles.

Source format: '#' starts a comment; several items may share a line.
  label:            define a label (program address)
  lit N | N         push a constant using one to three instructions
  jmp L / jz L / call L / jna L (jump while A != R)
  ALU words: nop dup over swap drop nip + - +c -c and or xor invert 2/ u2/
             < u< 0= 0<> @ @+ ! a! r@ r> rdrop n>r exit
  A word may carry '.ret' to fold a return into it, e.g.  +.ret
  .org N / .word N  (data directives go to the data image)
"""
import sys

L, ADD, SHR, FLAG = 0, 1, 2, 3
FT, FN, FQ, FAND, FOR, FXOR, FNOT, FZERO = range(8)
D0, DPUSH, DREPL, DPOP = 0, 1, 2, 3

def alu(tsel, lfn, dsp=D0, ret=0, st=0, ld=0, rpop=0, rpush=0, a=0):
    return (0b01 << 14) | a | (tsel << 11) | (lfn << 8) | (ret << 7) | (dsp << 5) | (st << 4) | (ld << 3) | (rpop << 2) | (rpush << 1)

WORDS = {
    'nop':    alu(L, FT),
    'dup':    alu(L, FT, DPUSH),
    'over':   alu(L, FN, DPUSH),
    'swap':   alu(L, FN, DREPL),
    'drop':   alu(L, FN, DPOP),
    'nip':    alu(L, FT, DPOP),
    '+':      alu(ADD, 0, DPOP),
    '-':      alu(ADD, 1, DPOP),       # N - T
    '+c':     alu(ADD, 0b010, DPOP),   # N + T + C   (carry flag, HAS_CARRY)
    '-c':     alu(ADD, 0b011, DPOP),   # N - T - !C  (borrow = not carry)
    'and':    alu(L, FAND, DPOP),
    'or':     alu(L, FOR, DPOP),
    'xor':    alu(L, FXOR, DPOP),
    'invert': alu(L, FNOT),
    'u2/':    alu(SHR, 0),
    '2/':     alu(SHR, 1),
    '<':      alu(FLAG, 0b001, DPOP),  # N < T signed -> 0/1 (lfn[0]=1 selects N-T)
    'u<':     alu(FLAG, 0b011, DPOP),
    '0=':     alu(FLAG, 0b101),
    '0<>':    alu(FLAG, 0b111),
    '@':      [alu(L, FT, ld=1), alu(L, FQ)],              # ( a -- mem[a] ): issue, then take Q
    'ld':     alu(L, FT, ld=1),        # issue a load from address T (T unchanged)
    'lda':    alu(L, FT, ld=1, a=1),   # issue a load from A, then A += 1
    'mul':    alu(L, FT, st=1, ld=1, a=1),          # issue N*T (MUL=1), low half read next as Q
    'mulh':   alu(L, FT, st=1, ld=1, a=1, rpop=1),  # issue N*T, unsigned high half
    '*':      [alu(L, FT, st=1, ld=1, a=1), alu(L, FQ, DPOP)],          # ( a b -- a*b low )
    '*h':     [alu(L, FT, st=1, ld=1, a=1, rpop=1), alu(L, FQ, DPOP)],  # ( a b -- a*b high, unsigned )
    'q':      alu(L, FQ, DPUSH),       # push Q: the loaded word, right after an issue
    'qr':     alu(L, FQ),              # T = Q: replace T with the loaded word
    '!':      alu(L, FN, DPOP, st=1),  # ( v a -- v )      mem[a] = v
    '!a':     alu(L, FT, DPOP, st=1),  # ( v a -- a )      mem[a] = v, keeps the address
    'r@':     alu(L, FQ, DPUSH),
    '@+':     [alu(L, FT, ld=1, a=1), alu(L, FQ, DPUSH)],  # ( -- mem[A] ), A += 1
    'a!':     alu(L, FN, DPOP, st=1, ld=1),  # ( x -- ) A = x
    'rdrop':  alu(L, FT, rpop=1),
    'r>':     alu(L, FQ, DPUSH, rpop=1),
    'n>r':    alu(L, FT, DPOP, rpush=1),   # ( a b -- b )  R: ( -- a )
    'exit':   alu(L, FT, ret=1),
}

DEFAULT_OPTS = dict(HAS_A=1, HAS_CARRY=1, IO_WRITE=1, IO_READ=0, IO_WAIT=0, MUL=0, PW=9, AW=9, SPW=5, RPW=5)

def is_alu(ins): return ins >> 14 == 0b01
def fields(ins):
    return dict(z=(ins >> 13) & 1, ss=(ins >> 11) & 3, lll=(ins >> 8) & 7, r=(ins >> 7) & 1, dd=(ins >> 5) & 3,
                S=(ins >> 4) & 1, L=(ins >> 3) & 1, P=(ins >> 2) & 1, N=(ins >> 1) & 1, a=ins & 1)

LEGAL_FN = {0: set(range(8)), 1: {0, 1, 2, 3}, 2: {0, 1}, 3: {1, 3, 5, 7}}

def legal(ins, opts=DEFAULT_OPTS):
    """None if the encoding is legal for these core options (docs/ISA.md sections 2 and 4), else the reason."""
    o = dict(DEFAULT_OPTS, **opts)
    if ins >> 15: return None
    if ins >> 14 == 0:
        kind, tgt = (ins >> 12) & 3, ins & 0xfff
        if kind == 3 and not o['HAS_A']: return 'jna needs HAS_A'
        if tgt >= (1 << o['PW']): return f'branch target {tgt} is beyond the {1 << o["PW"]}-word code memory'
        return None
    f = fields(ins)
    if f['z']: return 'ALU bit 13 is reserved'
    if f['lll'] not in LEGAL_FN[f['ss']]: return 'reserved function'
    if f['ss'] == 1 and f['lll'] in (2, 3) and not o['HAS_CARRY']: return '+c / -c need HAS_CARRY'
    m = (f['S'], f['L'])
    if m == (0, 0):
        if f['a']: return 'a = 1 without a load'
        if f['r'] + f['P'] + f['N'] > 1: return 'at most one of return, R pop and R push'
    elif m == (1, 0):
        if f['a']: return 'a = 1 on a store'
        if f['r']: return 'a store cannot return'
        if f['N']: return 'a store cannot push R'
        if (f['ss'], f['lll']) == (0, 2): return 'a store cannot read Q'
    elif m == (0, 1):
        if f['r']: return 'a load issue cannot return'
        if f['N']: return 'a load issue cannot push R'
        if f['a']:
            if not o['HAS_A']: return 'lda needs HAS_A'
        elif (f['ss'], f['lll']) != (0, 0): return 'ld from T must keep T'
    else:
        if f['a']:
            if not o['MUL']: return 'mul needs MUL'
            if f['r']: return 'a multiply issue cannot return'
        else:
            if not o['HAS_A']: return 'a! needs HAS_A'
            if f['P']: return 'S L = 11 with P = 1 and a = 0 is reserved'
            if f['r'] + f['N'] > 1: return 'at most one of return and R push'
    return None

def issues(ins):
    """'store', 'issue' (load or multiply) or None."""
    if not is_alu(ins): return None
    f = fields(ins)
    if (f['S'], f['L']) == (1, 0): return 'store'
    if f['L']: return 'issue' if not (f['S'] and not f['a']) else None
    return None

def uses_q(ins):
    return is_alu(ins) and (ins >> 11) & 3 == 0 and (ins >> 8) & 7 == 2
def uses_r(ins):
    return ins >> 12 == 0b0011 or (is_alu(ins) and (ins >> 7) & 1)

def check(prog, opts=DEFAULT_OPTS):
    """Raise SystemExit on a reserved encoding, a hazard or a program that does not fit."""
    o = dict(DEFAULT_OPTS, **opts)
    if len(prog) > (1 << o['PW']): raise SystemExit(f'program is {len(prog)} words; code memory holds {1 << o["PW"]}')
    for a, ins in enumerate(prog):
        why = legal(ins, o)
        if why: raise SystemExit(f'address {a}: {ins:04X}: {why}')
    for a in range(len(prog) - 1):
        k, nx = issues(prog[a]), prog[a + 1]
        if k == 'store' and (uses_q(nx) or uses_r(nx)):
            raise SystemExit(f'hazard at {a}: the word after a store must not read Q, return or jna; insert nop')
        if k == 'issue' and uses_r(nx):
            raise SystemExit(f'hazard at {a}: the word after a load or multiply issue must not return or jna')

def lit_words(n):
    """Literal value -> list of instruction words (1, 2 or 3, see docs/ISA.md section 3)."""
    n &= 0xffff
    def one(v): return 0x8000 | (v & 0x7fff)
    if n <= 0x3fff or n >= 0xc000: return [one(n)]
    if 0x6000 <= n <= 0x7fff: return [one((n << 1) | 0x8000), WORDS['u2/']]   # negative literal, logical shift
    a = 0x3fff if n < 0x8000 else 0xc000                                          # 0x4000-0x5FFF / 0x8000-0xBFFF
    return [one(a), one((n - a) & 0xffff), WORDS['+']]

def assemble(src, opts=DEFAULT_OPTS):
    """Assemble for a core with the given options. Returns (prog, data, labels)."""
    o = dict(DEFAULT_OPTS, **opts)
    data, dorg, labels2, seq = {}, None, {}, []
    for raw in src.splitlines():
        line = raw.split('#')[0].strip()
        if not line: continue
        t = line.split()
        k = 0
        while k < len(t):
            w = t[k]
            if w.endswith(':') and len(w) > 1:
                seq.append(('label', w[:-1])); k += 1
            elif w in ('lit', 'jmp', 'jz', 'call', 'jna', '.org', '.word'):
                seq.append((w, t[k+1])); k += 2
            elif w.lstrip('-').isdigit() or w.lower().startswith(('0x', '-0x')):
                seq.append(('lit', w)); k += 1
            else:
                seq.append(('w', w)); k += 1
    def num(v):
        try: return int(v, 0)
        except ValueError: return None
    pc = 0
    for kind, v in seq:          # pass 1: addresses (a label's value always fits one literal)
        if kind == 'label':
            if v in labels2: raise SystemExit(f'label {v} defined twice')
            labels2[v] = pc
        elif kind == '.org': dorg = int(v, 0)
        elif kind == '.word': data[dorg] = int(v, 0) & 0xffff; dorg += 1
        elif kind == 'lit': pc += len(lit_words(num(v))) if num(v) is not None else 1
        elif kind == 'w':
            w = v[:-4] if v.endswith('.ret') else v
            if w not in WORDS: raise SystemExit(f'unknown word {v}')
            pc += len(WORDS[w]) if isinstance(WORDS[w], list) else 1
        else: pc += 1
    def val(v):
        if v in labels2: return labels2[v]
        n = num(v)
        if n is None: raise SystemExit(f'unknown label {v}')
        return n
    NO_RET = {'ld', 'lda', 'mul', 'mulh', '!', '!a', 'r>', 'rdrop', 'n>r', 'exit'}
    prog = []
    for kind, v in seq:
        if kind == 'label' or kind in ('.org', '.word'): continue
        if kind == 'lit':
            n = val(v)
            if not -32768 <= n <= 0xffff: raise SystemExit(f'literal {v} does not fit in 16 bits')
            prog.extend(lit_words(n))
        elif kind in ('jmp', 'jz', 'call', 'jna'):
            t = val(v)
            if not 0 <= t < 4096: raise SystemExit(f'branch target {v} is out of range')
            prog.append(({'jmp': 0, 'jz': 1, 'call': 2, 'jna': 3}[kind] << 12) | t)
        else:
            w = v; ret = 0
            if w.endswith('.ret'): w = w[:-4]; ret = 1
            if isinstance(WORDS[w], list):
                if ret: raise SystemExit(f'{w} is two instructions and cannot carry .ret')
                prog.extend(WORDS[w]); continue
            if ret and w in NO_RET: raise SystemExit(f'{w} cannot carry .ret')
            prog.append(WORDS[w] | (ret << 7))
    check(prog, o)
    return prog, data, labels2

def opts_from_args(args):
    o = dict(DEFAULT_OPTS); k = 0
    flags = {'--no-a': ('HAS_A', 0), '--no-carry': ('HAS_CARRY', 0), '--mul': ('MUL', 1), '--io-read': ('IO_READ', 1),
             '--no-io-write': ('IO_WRITE', 0), '--io-wait': ('IO_WAIT', 1)}
    while k < len(args):
        if args[k] in flags: o[flags[args[k]][0]] = flags[args[k]][1]
        elif args[k] in ('--pw', '--aw'): o[args[k][2:].upper()] = int(args[k+1]); k += 1
        k += 1
    return o

def simulate(prog, data, W=16, max_cycles=100000, AW=None):
    """Architectural model: stacks as Python lists. Returns (cycles, stores, T)."""
    mask = (1 << W) - 1
    mem = dict(data); ds = [0, 0]; rs = []; pc = 0; cyc = 0; stores = []; T = 0; A = 0; C = 0
    pend = None    # word read by the previous instruction's load issue
    amask = (1 << (AW if AW else min(W, 16))) - 1
    def sx(v): return v - (1 << W) if v >> (W - 1) else v
    while cyc < max_cycles:
        ins = prog[pc]; cyc += 1; npc = pc + 1
        Qv = pend; pend = None
        if ins >> 15:
            n = ins & 0x7fff
            if n & 0x4000: n -= 0x8000
            ds.append(T); T = n & mask
        elif ins >> 14 == 0:
            kind = (ins >> 12) & 3; tgt = ins & 0xfff
            if kind == 0:
                if tgt == pc: break            # jmp to self = halt
                npc = tgt
            elif kind == 1:
                z = T == 0; T = ds.pop()
                if z: npc = tgt
            elif kind == 2:
                rs.append(pc + 1); npc = tgt
            else:
                R = rs[-1] if rs else 0
                if (A & amask) != (R & amask): npc = tgt
        else:
            tsel = (ins >> 11) & 3; lfn = (ins >> 8) & 7; ret = (ins >> 7) & 1
            dsp = (ins >> 5) & 3; st = (ins >> 4) & 1; ld = (ins >> 3) & 1; rpop = (ins >> 2) & 1; rpush = (ins >> 1) & 1; am = ins & 1
            aset = st and ld and not am
            muli = st and ld and am
            if st and ld: st = ld = 0
            if muli: rpop = 0
            N = ds[-1]; R = rs[-1] if rs else 0
            if Qv is not None: R = Qv
            if muli: pend = ((T * N) >> 16 if (ins >> 2) & 1 else (T * N)) & mask
            if ld and am: pend = mem.get(A & amask, 0) & mask; A = (A + 1) & amask
            elif ld: pend = mem.get(T, 0) & mask
            if tsel == L: Tn = [T, N, R, N & T, N | T, N ^ T, ~T & mask, 0][lfn]
            elif tsel == ADD:
                cin = C if lfn & 2 else (lfn & 1)
                full = N + ((T ^ mask) if lfn & 1 else T) + cin
                Tn = full & mask; C = full >> W
            elif tsel == SHR: Tn = (T >> 1) | ((T & (1 << (W-1))) if lfn & 1 else 0)
            else: Tn = [int(sx(N) < sx(T)), int(N < T), int(T == 0), int(T != 0)][lfn >> 1]
            if aset: A = T & amask
            if st: mem[T] = N; stores.append((T, N))
            if dsp == DPUSH: ds.append(T)
            elif dsp == DREPL: ds[-1] = T
            elif dsp == DPOP: ds.pop()
            if ret: npc = rs.pop()
            if rpop: rs.pop()
            if rpush: rs.append(N)
            T = Tn
        pc = npc
    return cyc, stores, T

if __name__ == '__main__':
    src = open(sys.argv[1]).read()
    W = int(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2].isdigit() else 16
    prog, data, labels = assemble(src, opts_from_args(sys.argv[2:]))
    cyc, stores, T = simulate(prog, data, W)
    print(f"{len(prog)} instructions, {cyc} cycles, T={T}, stores={stores[-8:]}")
