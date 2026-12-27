#!/usr/bin/env python3
"""Check the reduced CPU for a bounded number of clocks using Yosys SAT."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import hdl

CORE = Path(os.environ.get("CORE", Path(hdl.ROOT) / "miser16cpu.v"))
SIGNALS = (
    "rst,fresh,prev,stale,i_data,pc_s,T_s,tv,c_all,c_N,c_R,c_L,c_T,c_pc,"
    "c_swe,c_sa,c_mwe,c_st,c_cl,c_rp,c_ld,c_lda,c_ra,c_io"
)


def prove(job):
    mode, depth = job
    log = Path(hdl.build_dir("formal")) / f"{mode}_{depth}.log"
    # Clear a previous result before starting. A failed or timed-out solver
    # must never pass because an earlier run proved the same depth.
    log.write_text("")
    result = hdl.yosys(
        f'read_verilog -formal "{hdl.rel(CORE)}" verify/formal.v; '
        f'chparam -set WITH_IO {int(mode == "io")} formal_top; '
        "hierarchy -top formal_top; setattr -mod -unset keep_hierarchy; "
        "prep -top formal_top; flatten; chformal -lower; memory_map; opt -fast; "
        f"tee -o {hdl.rel(log)} sat -verify -seq {depth} -prove-asserts -set-assumes "
        "-enable_undef -set-def-inputs -set-init-def -set-init init 1 "
        f"-show-inputs -show {SIGNALS} -timeout 7000 formal_top",
        check=False,
    )
    success = result.returncode == 0 and "SAT proof finished - no model found: SUCCESS!" in log.read_text()
    if not success:
        print((result.stdout + result.stderr)[-2000:], file=sys.stderr)
    print(
        f"{mode}, {depth} cycles from reset: {'proved' if success else 'FAILED'} ({hdl.rel(log)})",
        flush=True,
    )
    return success


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    preset = parser.add_mutually_exclusive_group()
    preset.add_argument("--quick", action="store_true", help="8 cycles in both modes (default)")
    preset.add_argument("--medium", action="store_true", help="12 cycles in both modes")
    preset.add_argument("--long", action="store_true", help="24 cycles without I/O, 20 with I/O")
    parser.add_argument("mode", nargs="?", choices=("core", "io"), help="check a single mode")
    parser.add_argument("depth", nargs="?", type=int, help="cycles from reset for a single mode")
    args = parser.parse_args()
    if args.mode:
        if args.quick or args.medium or args.long or args.depth is None or args.depth < 2:
            parser.error("give one mode and a depth of at least 2, e.g. core 8")
        jobs = [(args.mode, args.depth)]
    else:
        depths = (24, 20) if args.long else (12, 12) if args.medium else (8, 8)
        jobs = list(zip(("core", "io"), depths))
    if not CORE.is_file():
        parser.error(f"CPU file not found: {CORE}")
    with ThreadPoolExecutor(min(2, hdl.JOBS)) as pool:
        outcomes = list(pool.map(prove, jobs))
    return 0 if all(outcomes) else 1


if __name__ == "__main__":
    sys.exit(main())
