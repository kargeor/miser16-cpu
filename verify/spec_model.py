"""Second reference model of Miser 16 CPU, written from ISA.md (ISA 1.0) alone.

It does not import the assembler or reuse its model. Every value carries a mask of defined bits, so
undefined state (T after reset, a reserved access, the junk upper bits of a call's return address) is
tracked and never compared. One call to step() is one clock cycle, including reset and wait-state cycles.
"""
FULL = 0xFFFF


class Stop(Exception):
    """The program depends on an undefined value (for example a branch on it); the run ends here."""


class Reserved(Exception):
    """The program used an encoding or a hazard that ISA.md reserves."""


def D(v):                       # a fully defined value
    return (v & FULL, FULL)


U = (0, 0)                      # a fully undefined value


def ok(x):
    return x[1] == FULL


def op1(f, a):
    return (f(a[0]) & FULL, FULL) if ok(a) else U


def op2(f, a, b):
    return (f(a[0], b[0]) & FULL, FULL) if ok(a) and ok(b) else U


def legal(ins, o):
    """ISA.md 2.2 to 2.5 and section 4. Returns None or a reason."""
    if ins & 0x8000:
        return None
    if ins >> 14 == 0:
        bb, t = (ins >> 12) & 3, ins & 0xFFF
        if bb == 3 and not o['HAS_A']:
            return 'jna without HAS_A'
        if t >= 1 << o['PW']:
            return 'target beyond code memory'
        return None
    z, ss, lll = (ins >> 13) & 1, (ins >> 11) & 3, (ins >> 8) & 7
    r, S, L, P, N, a = (ins >> 7) & 1, (ins >> 4) & 1, (ins >> 3) & 1, (ins >> 2) & 1, (ins >> 1) & 1, ins & 1
    if z:
        return 'z'
    fns = {0: range(8), 1: (0, 1, 2, 3) if o['HAS_CARRY'] else (0, 1), 2: (0, 1), 3: (1, 3, 5, 7)}
    if lll not in fns[ss]:
        return 'function'
    if (S, L) == (0, 0):
        return 'a' if a else ('r/P/N' if r + P + N > 1 else None)
    if (S, L) == (1, 0):
        return 'store fields' if a or r or N or (ss, lll) == (0, 2) else None
    if (S, L) == (0, 1):
        if r or N:
            return 'load fields'
        if a:
            return None if o['HAS_A'] else 'lda without HAS_A'
        return None if (ss, lll) == (0, 0) else 'ld must keep T'
    if a:
        return None if o['MUL'] and not r else 'mul'
    if not o['HAS_A'] or P or r + N > 1:
        return 'a!'
    return None


class Model:
    def __init__(self, code, data, o, io_read_fn=None):
        self.o = o
        self.code = list(code) + [0] * ((1 << o['PW']) - len(code))
        self.amask = (1 << o['AW']) - 1
        self.mem = [D(data.get(k, 0)) for k in range(1 << o['AW'])]
        self.io_read_fn = io_read_fn or (lambda addr, cyc: 0)
        self.pc, self.sp, self.rsp = 0, 0, 0
        self.T, self.A, self.C = U, U, U
        self.prev = None        # what the previous completed instruction left for Q
        self.fresh = True       # first instruction after reset
        self.counts = {'reserved_access': 0, 'ds_wrap': 0, 'rs_wrap': 0}

    # ---- addresses (ISA.md 1.1, 1.2)
    def DS(self, k):
        o = self.o
        return (1 << o['AW']) - (1 << o['SPW']) + (k % (1 << o['SPW']))

    def RS(self, k):
        return k % (1 << self.o['RPW'])

    def in_stack_area(self, addr):
        o = self.o
        return addr < (1 << o['RPW']) or addr >= (1 << o['AW']) - (1 << o['SPW'])

    def reset_cycle(self):
        self.pc = self.sp = self.rsp = 0
        self.T = self.A = self.C = U
        self.prev = None
        self.fresh = True
        return dict(rst=True, pc=0, sp=0, rsp=0, T=U, A=U, C=U, writes=[], io=[])

    def state(self, writes, io, held=False):
        return dict(rst=False, held=held, pc=self.pc, sp=self.sp, rsp=self.rsp, T=self.T,
                    A=self.A if self.o['HAS_A'] else None, C=self.C if self.o['HAS_CARRY'] else None,
                    writes=writes, io=io)

    def step(self, cyc, rst=False, io_ready=True):
        if rst:
            return self.reset_cycle()
        o = self.o
        ins = self.code[self.pc]
        why = legal(ins, o)
        if why:
            raise Reserved(f'pc {self.pc}: {ins:04X} reserved ({why})')
        Nv = U if self.fresh else self.mem[self.DS(self.sp)]
        Rv = U if self.fresh else self.mem[self.RS(self.rsp)]
        prev = self.prev
        if self.fresh:
            Q = U
        elif prev is None:
            Q = Rv
        elif prev[0] == 'store':
            Q = U
        elif prev[0] == 'word':
            Q = prev[1]
        else:                           # 'io': the read happens in this instruction
            Q = None
        is_alu = ins >> 14 == 1
        f = dict(ss=(ins >> 11) & 3, lll=(ins >> 8) & 7, r=(ins >> 7) & 1, dd=(ins >> 5) & 3, S=(ins >> 4) & 1,
                 L=(ins >> 3) & 1, P=(ins >> 2) & 1, N=(ins >> 1) & 1, a=ins & 1)
        # ---- hazard rule (ISA.md 2.6), checked on what actually executes
        reads_q = is_alu and f['ss'] == 0 and f['lll'] == 2
        uses_r = (ins >> 12) == 3 or (is_alu and f['r'])
        if prev is not None and prev[0] == 'store' and (reads_q or uses_r):
            raise Reserved(f'pc {self.pc}: hazard after a store')
        if prev is not None and prev[0] in ('word', 'io') and uses_r:
            raise Reserved(f'pc {self.pc}: hazard after an issue')
        # ---- I/O accesses of this instruction (ISA.md 6)
        io_store = io_read = False
        if is_alu and (f['S'], f['L']) == (1, 0):
            if not ok(self.T):
                raise Stop('store to an undefined address')
            io_store = bool(self.T[0] & 0x8000) and bool(o['IO_WRITE'])
        if prev is not None and prev[0] == 'io':
            io_read = True
        if o['IO_WAIT'] and (io_store or io_read) and not io_ready:
            return self.state([], [('wait',)], held=True)
        io_events = []
        if io_read:
            addr = prev[1]
            Q = D(self.io_read_fn(addr, cyc))
            io_events.append(('r', addr))
        writes = []                     # (address, value) data RAM writes, from start-of-cycle values
        T, A, C, pc, sp, rsp = self.T, self.A, self.C, self.pc, self.sp, self.rsp
        npc = (pc + 1) % (1 << o['PW'])
        nprev = None
        if ins & 0x8000:                                    # literal
            v = ins & 0x7FFF
            if v & 0x4000:
                v |= 0x8000
            writes.append((self.DS(sp + 1), T))
            sp += 1
            T = D(v)
        elif ins >> 14 == 0:                                # branch
            bb, tgt = (ins >> 12) & 3, ins & 0xFFF
            if bb == 0:
                npc = tgt
            elif bb == 1:
                if not ok(T):
                    raise Stop('jz on an undefined value')
                if T[0] == 0:
                    npc = tgt
                T = Nv
                sp -= 1
            elif bb == 2:
                rsp += 1
                writes.append((self.RS(rsp), ((pc + 1) % (1 << o['PW']), (1 << o['PW']) - 1)))
                npc = tgt
            else:
                am = self.amask
                if (A[1] & am) != am or (Rv[1] & am) != am:
                    raise Stop('jna on an undefined value')
                if (A[0] & am) != (Rv[0] & am):
                    npc = tgt
        else:                                               # ALU
            ss, lll = f['ss'], f['lll']
            if ss == 0:
                if lll == 2 and Q is None:
                    raise Reserved('Q read with no value')
                newT = [T, Nv, Q, op2(lambda n, t: n & t, Nv, T), op2(lambda n, t: n | t, Nv, T),
                        op2(lambda n, t: n ^ t, Nv, T), op1(lambda t: ~t, T), D(0)][lll]
            elif ss == 1:
                sub = lll & 1
                if lll & 2:
                    cin = C
                else:
                    cin = D(sub)
                if ok(Nv) and ok(T) and ok(cin):
                    tt = (~T[0] & FULL) if sub else T[0]
                    full = Nv[0] + tt + (cin[0] & 1)
                    newT, C = D(full), D(full >> 16)
                else:
                    newT, C = U, U
            elif ss == 2:
                newT = op1(lambda t: (t >> 1) | (t & 0x8000 if lll & 1 else 0), T)
            else:
                def sx(x):
                    return x - 0x10000 if x & 0x8000 else x
                fn = {1: lambda n, t: int(sx(n) < sx(t)), 3: lambda n, t: int(n < t),
                      5: lambda n, t: int(t == 0), 7: lambda n, t: int(t != 0)}[lll]
                if lll in (5, 7):
                    newT = op1(lambda t: fn(0, t), T)
                else:
                    newT = op2(fn, Nv, T)
            m = (f['S'], f['L'])
            if m == (1, 0):                                 # store
                addr = T[0]
                if addr & 0x8000 and o['IO_WRITE']:
                    io_events.append(('w', addr & 0x7FFF, Nv))
                else:
                    ra = addr & self.amask
                    if addr & 0x8000 or self.in_stack_area(ra):
                        self.counts['reserved_access'] += 1
                        writes.append((ra, U))
                    else:
                        writes.append((ra, Nv))
                nprev = ('store',)
            elif m == (0, 1):                               # load issue
                if f['a']:
                    if (A[1] & self.amask) != self.amask:
                        raise Stop('lda with undefined A')
                    ra = A[0] & self.amask
                    A = D((A[0] + 1) & self.amask)
                    val = U if self.in_stack_area(ra) else self.mem[ra]
                    if self.in_stack_area(ra):
                        self.counts['reserved_access'] += 1
                    nprev = ('word', val)
                else:
                    if not ok(T):
                        raise Stop('ld from an undefined address')
                    addr = T[0]
                    if addr & 0x8000 and o['IO_READ']:
                        nprev = ('io', addr & 0x7FFF)
                    else:
                        ra = addr & self.amask
                        bad = bool(addr & 0x8000) or self.in_stack_area(ra)
                        if bad:
                            self.counts['reserved_access'] += 1
                        nprev = ('word', U if bad else self.mem[ra])
            elif m == (1, 1):
                if f['a']:                                  # multiply issue
                    if ok(Nv) and ok(T):
                        prod = Nv[0] * T[0]
                        val = D(prod >> 16) if f['P'] else D(prod)
                    else:
                        val = U
                    nprev = ('word', val)
                else:                                       # a!
                    A = D(T[0] & self.amask) if (T[1] & self.amask) == self.amask else U
            # data stack (dd)
            dd = f['dd']
            if dd == 1:
                writes.append((self.DS(sp + 1), T))
                sp += 1
            elif dd == 2:
                writes.append((self.DS(sp), T))
            elif dd == 3:
                sp -= 1
            # return stack
            if f['r']:
                pm = (1 << o['PW']) - 1
                if (Rv[1] & pm) != pm:
                    raise Stop('return to an undefined address')
                npc = Rv[0] & pm
                rsp -= 1
            if f['P'] and m != (1, 1):
                rsp -= 1
            if f['N']:
                rsp += 1
                writes.append((self.RS(rsp), Nv))
            T = newT
        # wrap counters (circular stacks, ISA.md 1.1)
        if sp < 0 or sp >= 1 << o['SPW']:
            self.counts['ds_wrap'] += 1
        if rsp < 0 or rsp >= 1 << o['RPW']:
            self.counts['rs_wrap'] += 1
        sp %= 1 << o['SPW']
        rsp %= 1 << o['RPW']
        # collisions: two writes to one word in a cycle are reserved (only reachable through stack areas)
        seen = {}
        for a_, v in writes:
            seen[a_] = U if a_ in seen else v
        for a_, v in seen.items():
            self.mem[a_] = v
        writes = [(a_, seen[a_]) for a_, _ in writes]         # a collided word is undefined in every report
        self.T, self.A, self.C, self.pc, self.sp, self.rsp = T, A, C, npc, sp, rsp
        self.prev = nprev
        self.fresh = False
        return self.state(writes, io_events)
