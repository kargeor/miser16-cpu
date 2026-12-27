#!/usr/bin/env python3
"""Replay a failing random program and show the model alongside the RTL.

  python3 verify/dbg.py FIRST_SEED SEED CYCLE [HISTORY] [--cycles N]

Use the fuzz run's initial seed and the failing seed and cycle from its FAIL line.
For a nondefault run length, pass the original cycle count to reproduce its resets.
Set CORE the same way as for the failing run.
RTL columns are cycle, reset, pc, T, sp, rsp, A, C | RAM writes | I/O.
"""

import argparse
import random
import sys

import fuzz


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("first_seed", type=int)
    parser.add_argument("seed", type=int)
    parser.add_argument("cycle", type=int)
    parser.add_argument("history", type=int, nargs="?", default=8)
    parser.add_argument("--cycles", type=int, default=fuzz.DEFAULT_CYCLES)
    args = parser.parse_args()
    index, offset = divmod(args.seed - args.first_seed, fuzz.SEED_STRIDE)
    configurations = list(fuzz.option_sets())
    if not 0 <= index < len(configurations):
        parser.error("seed is outside the range for these option sets")
    if not 0 <= args.cycle < args.cycles or args.history < 0:
        parser.error("cycle must be inside the run and history must be nonnegative")

    options = configurations[index]
    exe = fuzz.build(options)
    # Each preceding program consumes part of the same shuffled ALU sequence.
    words = fuzz.encoding_cycle(options, args.first_seed, index)
    for seed in range(args.seed - offset, args.seed):
        fuzz.Gen(options, random.Random(seed), words).program()

    model, resets, inputs, lines, _ = fuzz.prepare_run(options, exe, args.seed, args.cycles, words)
    print(fuzz.key(options))
    for tick in range(args.cycle + 1):
        pc = model.pc
        ready = inputs[tick][0]
        state = model.step(tick, rst=tick in resets, io_ready=ready)
        if tick >= args.cycle - args.history:
            instruction = model.code[pc]
            print(
                tick,
                "rst" if tick in resets else "",
                "ready" if ready else "NOTREADY",
                f"pc {pc} ins {instruction:04X} {fuzz.classify(instruction)}",
                "model T",
                state["T"],
                "held" if state.get("held") else "",
                state["io"],
            )
            print("   rtl:", lines[tick])


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, fuzz.Stop, fuzz.Reserved) as error:
        sys.exit(str(error))
