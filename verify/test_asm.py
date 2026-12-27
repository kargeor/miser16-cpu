"""Checks that the ISA 1.0 assembler refuses what ISA.md reserves and builds every 16-bit constant correctly."""

import itertools
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tools"))
sys.path.insert(0, HERE)
import miser16asm
from spec_model import Model, legal as spec_legal


def refused(src, opts=None):
    try:
        miser16asm.assemble(src, opts or {})
        return False
    except SystemExit:
        return True


cases = [
    ("mul without MUL", "lit 3 lit 4 * drop h: jmp h", {}, True),
    ("mul with MUL", "lit 3 lit 4 * drop h: jmp h", {"MUL": 1}, False),
    ("+c without carry", "lit 1 lit 2 +c h: jmp h", {"HAS_CARRY": 0}, True),
    ("jna without A", "l: jna l", {"HAS_A": 0}, True),
    ("lda without A", "lda q h: jmp h", {"HAS_A": 0}, True),
    ("a! without A", "lit 64 a! h: jmp h", {"HAS_A": 0}, True),
    ("store with .ret", "lit 1 lit 64 !.ret", {}, True),
    ("!a with .ret", "lit 1 lit 64 !a.ret", {}, True),
    ("mul with .ret", "lit 1 lit 2 mul.ret", {"MUL": 1}, True),
    ("ld with .ret", "lit 64 ld.ret", {}, True),
    ("r> with .ret (two R pops)", "r>.ret", {}, True),
    ("rdrop with .ret", "rdrop.ret", {}, True),
    ("n>r with .ret", "lit 1 lit 2 n>r.ret", {}, True),
    ("+ with .ret", "+.ret", {}, False),
    ("Q read after a store", "lit 1 lit 64 ! q h: jmp h", {}, True),
    ("exit after a store", "lit 1 lit 64 ! exit", {}, True),
    ("jna after a store", "lit 1 lit 64 ! l: jna l", {}, True),
    ("nop after a store is fine", "lit 1 lit 64 ! nop exit", {}, False),
    ("exit after a load issue", "lit 64 ld exit", {}, True),
    ("jna after lda", "lda l: jna l", {}, True),
    ("q after a load issue is fine", "lit 64 ld q h: jmp h", {}, False),
    ("exit after a multiply issue", "lit 1 lit 2 mul exit", {"MUL": 1}, True),
    ("branch beyond code memory", "jmp 600", {}, True),
    ("branch beyond PW=10 memory is fine with PW=10", "jmp 600", {"PW": 10}, False),
    ("program too big", "nop " * 513, {}, True),
    ("literal too big", "lit 70000", {}, True),
]


def main():
    fails = 0
    for name, src, opts, want in cases:
        got = refused(src, opts)
        if got != want:
            fails += 1
            print("FAIL", name, "refused" if got else "accepted")
    # every 16-bit constant, including the 2- and 3-word ones
    o = dict(miser16asm.DEFAULT_OPTS)
    sizes = {1: 0, 2: 0, 3: 0}
    for v in range(0x10000):
        words = miser16asm.lit_words(v)
        sizes[len(words)] += 1
        m = Model(words + [len(words)], {}, o)
        m.step(0, rst=True)
        for c in range(len(words)):
            m.step(c + 1)
        if m.T != (v, 0xFFFF):
            fails += 1
            print("FAIL constant", hex(v), m.T)
            break
    # the assembler's idea of a legal word against the spec model's, for every branch and ALU word and option set
    npairs = 0
    for a, c, m in itertools.product((0, 1), repeat=3):
        o = dict(miser16asm.DEFAULT_OPTS, HAS_A=a, HAS_CARRY=c, MUL=m)
        for w in range(0x8000):
            npairs += 1
            if (miser16asm.legal(w, o) is None) != (spec_legal(w, o) is None):
                fails += 1
                print("FAIL legality", hex(w), o)
                break
    print(
        f"{len(cases)} assembler cases; {npairs} word and option pairs; constants by size {sizes}; failures {fails}"
    )
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
