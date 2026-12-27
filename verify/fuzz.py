#!/usr/bin/env python3
"""Constrained-random verification: the spec model (spec_model.py) against the RTL, full state every cycle.

  python3 verify/fuzz.py [programs_per_option_set] [cycles] [first_seed] [only_key]      (defaults 20 3000 1)
  JOBS=n sets how many option sets run at once; CORE=file.v tests another core file; the report goes to build/fuzz/.

For every option combination it builds the core with Yosys CXXRTL, generates random legal programs
(legality from the assembler's rules, checked again by the spec model's own rules), random data, random
mid-program resets and random io_ready wait states, and compares PC, T, sp, rsp, A, C, every RAM write
and every I/O access, cycle by cycle. Values the ISA leaves undefined are not compared.
"""

import argparse
import collections
import concurrent.futures
import itertools
import json
import os
import random
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, HERE)
import hdl
import miser16asm
from rtl_names import core_names
from spec_model import Model, Stop, Reserved

BUILD = hdl.build_dir("fuzz")
DEFAULT_CORE = os.path.join(ROOT, "miser16cpu.v")
CORE = os.path.abspath(os.environ.get("CORE", DEFAULT_CORE))
SEED_STRIDE = 100000  # One distinct range per configuration, even in a filtered run.
DEFAULT_CYCLES = 3000


def key(o):
    return "_".join(f"{k}{o[k]}" for k in sorted(o))


def build(o):
    k = key(o)
    core_tag = "" if CORE == DEFAULT_CORE else "_" + os.path.splitext(os.path.basename(CORE))[0]
    exe = os.path.join(BUILD, "h_" + k + core_tag)
    deps = [
        CORE,
        __file__,
        hdl.__file__,
        os.path.join(HERE, "rtl_names.py"),
        os.path.join(HERE, "harness.cc"),
    ]
    if os.path.exists(exe) and os.path.getmtime(exe) > max(map(os.path.getmtime, deps)):
        return exe
    d = hdl.build_dir("fuzz", "src_" + k + core_tag)  # core.cc for this option set; harness.cc includes it
    params = " ".join(
        f"-set {p} {o[p]}"
        for p in ("PW", "AW", "SPW", "RPW", "HAS_A", "HAS_CARRY", "IO_WRITE", "IO_READ", "IO_WAIT", "MUL")
    )
    with open(CORE) as f:
        top, names = core_names(f.read())
    # Keep the CXXRTL fields read by harness.cc stable across core revisions.
    rename = f"rename {top} miser16cpu; " if top != "miser16cpu" else ""
    probes = "".join(f"rename {names[reg]} {reg}; " for reg in ("T", "A", "C") if reg in names)
    hdl.yosys(
        f'read_verilog "{hdl.rel(CORE)}"; {rename}chparam {params} miser16cpu; hierarchy -top miser16cpu; '
        f"cd miser16cpu; {probes}cd ..; write_cxxrtl -g4 {hdl.rel(d)}/core.cc"
    )
    return hdl.compile_cxx([os.path.join(HERE, "harness.cc")], exe, [d, hdl.cxxrtl_include()])


# ---------------- generator ----------------
def legal_alu(o):
    return [i for i in range(0x4000, 0x8000) if miser16asm.legal(i, o) is None]


def classify(ins):
    if ins & 0x8000:
        return "lit"
    if ins >> 14 == 0:
        return ["jmp", "jz", "call", "jna"][(ins >> 12) & 3]
    f = miser16asm.fields(ins)
    m = (f["S"], f["L"])
    if m == (1, 0):
        return "store"
    if m == (0, 1):
        return "lda" if f["a"] else "ld"
    if m == (1, 1):
        return "mul" if f["a"] else "a!"
    base = ["logic", "add", "shr", "cmp"][f["ss"]]
    if f["r"]:
        base += ".ret"
    elif f["P"]:
        base += ".rpop"
    elif f["N"]:
        base += ".rpush"
    return base


class Gen:
    def __init__(self, o, rng, cycle=None):
        self.o, self.rng = o, rng
        self.cycle = cycle  # shared iterator over every legal ALU word, for encoding coverage
        self.alu = legal_alu(o)
        self.by = collections.defaultdict(list)
        for i in self.alu:
            self.by[classify(i)].append(i)
        self.plain = [i for i in self.alu if miser16asm.issues(i) is None and not (i >> 3) & 3 == 3]
        self.size = 1 << o["PW"]
        self.amax = 1 << o["AW"]
        self.lo = 1 << o["RPW"]
        self.hi = self.amax - (1 << o["SPW"])  # legal data area [lo, hi)

    def ok_after(self, prev, ins):
        k = miser16asm.issues(prev) if prev is not None else None
        if k == "store":
            return not (miser16asm.uses_q(ins) or miser16asm.uses_r(ins))
        if k == "issue":
            return not miser16asm.uses_r(ins)
        return True

    def lit(self, v):
        return miser16asm.lit_words(v)

    def data_addr(self):
        return self.rng.randrange(self.lo, self.hi)

    def chunk(self):
        r, o = self.rng, self.o
        c = r.random()
        if c < 0.18 and self.cycle is not None:
            return [next(self.cycle)]
        if c < 0.28:
            return [r.choice(self.plain)]
        if c < 0.30:
            return [r.choice(self.alu)]  # any legal word, uncontrolled addresses too
        if c < 0.38:
            return [0x8000 | r.randrange(0x8000)]
        if c < 0.46:  # store to RAM or I/O
            addr = (
                self.data_addr() if not o["IO_WRITE"] or r.random() < 0.6 else r.randrange(0x8000, 0x10000)
            )
            return self.lit(addr) + [r.choice(self.by["store"])]
        if c < 0.56:  # load issue + consumer
            io = o["IO_READ"] and r.random() < 0.4
            addr = r.randrange(0x8000, 0x10000) if io else self.data_addr()
            return self.lit(addr) + [r.choice(self.by["ld"]), self.consumer()]
        if c < 0.66 and o["HAS_A"]:  # A loop body
            k = r.randrange(1, 6)
            a = r.randrange(self.lo, self.hi - k)
            out = self.lit(a) + [r.choice(self.by["a!"])]
            for _ in range(k):
                out += [r.choice(self.by["lda"]), self.consumer()]
            return out
        if c < 0.72 and o["MUL"]:
            return [r.choice(self.by["mul"]), self.consumer()]
        if c < 0.84:  # branch anywhere
            kinds = [0, 1, 2] + ([3] if o["HAS_A"] else [])
            return [(r.choice(kinds) << 12) | r.randrange(self.size)]
        if c < 0.90:  # push or pop runs, for stack wrap
            n = r.randrange(4, 40)
            w = 0x8000 | r.randrange(0x8000) if r.random() < 0.5 else miser16asm.WORDS["drop"]
            return [w] * n
        if c < 0.95:  # return-stack runs
            n = r.randrange(4, 40)
            return [
                r.choice([miser16asm.WORDS["n>r"], miser16asm.WORDS["rdrop"], miser16asm.WORDS["r>"]])
            ] * n
        return [r.choice(self.alu)]

    def consumer(self):
        r = self.rng
        if r.random() < 0.6:
            return r.choice(
                [miser16asm.WORDS["qr"], miser16asm.WORDS["q"], miser16asm.WORDS["r>"]]
                + [i for i in self.by["logic"] if (i >> 8) & 7 == 2][:64]
            )
        while True:
            i = r.choice(self.alu)
            if not miser16asm.uses_r(i) and miser16asm.issues(i) is None:
                return i

    def program(self):
        # prologue (re-run after every reset): define T, fill the data stack, define C and A
        code = [0x8000 | self.rng.randrange(0x8000)]
        code += [0x8000 | self.rng.randrange(0x8000) for _ in range(1 << self.o["SPW"])]
        if self.o["HAS_CARRY"]:
            code += [0x8000, 0x8000, miser16asm.WORDS["+"], miser16asm.WORDS["drop"]]
        if self.o["HAS_A"]:
            code += self.lit(self.data_addr()) + [miser16asm.WORDS["a!"]]
        while len(code) < self.size - 1:
            for w in self.chunk():
                if len(code) >= self.size - 1:
                    break
                while code and not self.ok_after(code[-1], w):
                    w = self.rng.choice(self.alu)
                code.append(w)
        code.append(0x0000)  # jmp 0 closes the loop
        miser16asm.check(code, self.o)
        return code


# ---------------- one run ----------------
def compare_val(model, rtl):
    v, m = model
    return (v & m) == (rtl & m)


def encoding_cycle(options, first_seed, index):
    words = legal_alu(options)
    random.Random(first_seed + index).shuffle(words)
    return itertools.cycle(words)


def prepare_run(o, exe, seed, ncyc, cycle):
    """Drive both simulators from one deterministic input trace, also used for replay."""
    rng = random.Random(seed)
    code = Gen(o, rng, cycle).program()
    data = {a: rng.randrange(0x10000) for a in range(1 << o["AW"])}
    rst = {0, 1, 2}
    if ncyc > 15:
        for _ in range(rng.choice([0, 0, 1, 2, 3])):
            start = rng.randrange(10, ncyc - 5)
            rst.update(range(start, start + rng.randrange(1, 4)))

    # Keep device responses independent of how many random draws made the program.
    # Each cycle supplies ready, read data and a substitute for undefined RAM data.
    device = random.Random(f"miser16-io-{seed}")
    inputs = [
        (device.randrange(3) != 0, device.getrandbits(16), device.getrandbits(16)) for _ in range(ncyc)
    ]
    with tempfile.TemporaryDirectory(dir=BUILD) as directory:
        path = os.path.join(directory, "inputs.txt")
        with open(path, "w") as job:
            job.write(f'{ncyc} {o["IO_WAIT"]}\n')
            job.write("".join(f"{word:04x}\n" for word in code))
            job.write("".join(f"{word:04x}\n" for word in data.values()))
            for tick, (ready, value, collision) in enumerate(inputs):
                job.write(f"{int(tick in rst)} {int(ready)} {value:04x} {collision:04x}\n")
        result = subprocess.run([exe, path], capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(
            f"RTL harness failed for seed {seed} ({result.returncode}): {result.stderr.strip()}"
        )
    lines = result.stdout.splitlines()
    stats = result.stderr.split()
    if len(lines) != ncyc or len(stats) != 2 or stats[0] != "collisions" or not stats[1].isdigit():
        raise RuntimeError(
            f"Incomplete RTL trace for seed {seed}: {len(lines)} of {ncyc} cycles, {result.stderr.strip()}"
        )
    model = Model(code, data, o, io_read_fn=lambda addr, tick: inputs[tick][1])
    return model, rst, inputs, lines, int(stats[1])


def run(o, exe, seed, ncyc, cov, cycle):
    m, rst, inputs, lines, collisions = prepare_run(o, exe, seed, ncyc, cycle)
    cov["collisions"] += collisions
    compared = 0
    prev_ins = None
    for c in range(ncyc):
        ready = inputs[c][0]
        pc_before = m.pc
        try:
            st = m.step(c, rst=c in rst, io_ready=ready)
        except Stop as e:
            cov["stops"] += 1
            cov["stop_reasons"][str(e)] += 1
            break
        except Reserved as e:
            return f"seed {seed}: spec model says reserved: {e}"
        head, wr, io = lines[c].split("|")
        h = list(map(int, head.split()))
        rpc, rT, rsp_, rrsp, rA, rC = h[2:8]
        errs = []
        if st["pc"] != rpc:
            errs.append(f'pc {st["pc"]} vs {rpc}')
        if st["sp"] != rsp_:
            errs.append(f'sp {st["sp"]} vs {rsp_}')
        if st["rsp"] != rrsp:
            errs.append(f'rsp {st["rsp"]} vs {rrsp}')
        if not compare_val(st["T"], rT):
            errs.append(f'T {st["T"]} vs {rT}')
        if st["A"] is not None and not compare_val(st["A"], rA):
            errs.append(f'A {st["A"]} vs {rA}')
        if st["C"] is not None and not compare_val(st["C"], rC):
            errs.append(f'C {st["C"]} vs {rC}')
        rw = sorted(tuple(map(int, x.split("="))) for x in wr.split())
        mw = sorted(st["writes"], key=lambda x: x[0])
        if [a for a, _ in rw] != [a for a, _ in mw] or not all(
            compare_val(v, rv) for (_, v), (_, rv) in zip(mw, rw)
        ):
            errs.append(f"writes {mw} vs {rw}")
        rio = io.split()
        mio = []
        for e in st["io"]:
            if e[0] == "w":
                mio.append(("w", e[1], e[2]))
            elif e[0] == "r":
                mio.append(("r", e[1]))
        rio_p = [
            ("w", int(x[1:].split("=")[0]), int(x.split("=")[1])) if x[0] == "w" else ("r", int(x[1:]))
            for x in rio
        ]
        if len(rio_p) != len(mio) or any(
            a[0] != b[0] or a[1] != b[1] or (a[0] == "w" and not compare_val(a[2], b[2]))
            for a, b in zip(mio, rio_p)
        ):
            errs.append(f"io {mio} vs {rio_p}")
        if errs:
            ins = m.code[pc_before]
            return f"seed {seed} cycle {c} pc {pc_before} ins {ins:04X} ({classify(ins)}): " + "; ".join(
                errs
            )
        compared += 1
        if st["rst"]:
            cov["reset_cycles"] += 1
            prev_ins = None
            continue
        if st.get("held"):
            cov["wait_cycles"] += 1
            continue
        ins = m.code[pc_before]
        if ins >> 14 == 1:
            cov["enc"].add(ins)
        cls = classify(ins)
        if prev_ins is not None:
            cov["pairs"].add((classify(prev_ins), cls))
        prev_ins = ins
        cov["io_w"] += sum(1 for e in st["io"] if e[0] == "w")
        cov["io_r"] += sum(1 for e in st["io"] if e[0] == "r")
    cov["cycles"] += compared
    cov["runs"] += 1
    for k in ("reserved_access", "ds_wrap", "rs_wrap"):
        cov[k] += m.counts[k]
    return None


def option_sets():
    for a, c, w, r, wt, mu in itertools.product([0, 1], repeat=6):
        yield dict(
            HAS_A=a, HAS_CARRY=c, IO_WRITE=w, IO_READ=r, IO_WAIT=wt, MUL=mu, PW=9, AW=9, SPW=5, RPW=5
        )
    yield dict(miser16asm.DEFAULT_OPTS, SPW=4, RPW=4)
    yield dict(miser16asm.DEFAULT_OPTS, PW=10, AW=10, MUL=1, IO_READ=1, IO_WAIT=1)
    yield dict(miser16asm.DEFAULT_OPTS, AW=12, SPW=6, RPW=3)


def one_set(job):
    """All programs for one option set. Runs in a worker process."""
    idx, o, nprog, ncyc, seed0 = job
    k = key(o)
    exe = build(o)
    cov = collections.Counter()
    cov["enc"] = set()
    cov["pairs"] = set()
    cov["stop_reasons"] = collections.Counter()
    cycle = encoding_cycle(o, seed0, idx)
    fail = None
    for n in range(nprog):
        seed = seed0 + idx * SEED_STRIDE + n
        err = run(o, exe, seed, ncyc, cov, cycle)
        if err:
            fail = f"{k}: {err}"
            break
    nleg = len(legal_alu(o))
    line = (
        f'{k}: runs {cov["runs"]} cycles {cov["cycles"]} enc {len(cov["enc"])}/{nleg} pairs {len(cov["pairs"])} '
        f'resets {cov["reset_cycles"]} waits {cov["wait_cycles"]} io_w {cov["io_w"]} io_r {cov["io_r"]} '
        f'ds_wrap {cov["ds_wrap"]} rs_wrap {cov["rs_wrap"]} reserved {cov["reserved_access"]} coll {cov["collisions"]} stops {cov["stops"]}'
    )
    rep = dict(
        key=k,
        line=line,
        stops=dict(cov["stop_reasons"]),
        enc=sorted(cov["enc"]),
        nlegal=nleg,
        pairs=sorted(map(list, cov["pairs"])),
    )
    return (
        rep,
        {
            x: cov[x]
            for x in (
                "runs",
                "cycles",
                "reset_cycles",
                "wait_cycles",
                "io_w",
                "io_r",
                "ds_wrap",
                "rs_wrap",
                "stops",
                "collisions",
            )
        },
        fail,
    )


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("programs", nargs="?", type=int, default=20)
    parser.add_argument("cycles", nargs="?", type=int, default=DEFAULT_CYCLES)
    parser.add_argument("first_seed", nargs="?", type=int, default=1)
    parser.add_argument("only_key", nargs="?", help="run configurations with this substring in their name")
    args = parser.parse_args()
    nprog, ncyc, seed0, only = args.programs, args.cycles, args.first_seed, args.only_key
    if not 1 <= nprog <= SEED_STRIDE:
        parser.error(f"programs must be between 1 and {SEED_STRIDE} for unambiguous seed replay")
    if ncyc < 4:
        parser.error("cycles must include three clocks of reset and at least one instruction")
    jobs = [(i, o, nprog, ncyc, seed0) for i, o in enumerate(option_sets()) if not only or only in key(o)]
    if not jobs:
        sys.exit(f"no option set matches {only}")
    total = collections.Counter()
    fails = []
    report = []
    enc = set()
    pairs = set()
    with concurrent.futures.ProcessPoolExecutor(hdl.JOBS) as ex:
        for rep, tot, fail in ex.map(one_set, jobs):
            if fail:
                fails.append(fail)
                print("FAIL", fail, flush=True)
            if os.environ.get("VERBOSE"):
                print(rep["line"], flush=True)
            report.append(rep)
            total.update(tot)
            enc |= set(rep["enc"])
            pairs |= set(map(tuple, rep["pairs"]))
    nleg = len(set().union(*(legal_alu(j[1]) for j in jobs)))
    print(
        f'{len(jobs)} option sets, {total["runs"]} programs, {total["cycles"]} cycles compared, seed {seed0}; '
        f"{len(enc)} of {nleg} legal ALU words run, {len(pairs)} pairs of instruction kinds; {len(fails)} failures"
    )
    out = os.path.join(BUILD, f"report_{seed0}_{nprog}x{ncyc}.json")
    with open(out, "w") as f:
        json.dump(dict(report=report, total=dict(total), fails=fails), f, indent=1)
    print("report:", hdl.rel(out))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as error:
        sys.exit(str(error))
