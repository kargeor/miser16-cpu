#!/usr/bin/env python3
"""Run the assembler and RTL examples. Add --all for random programs and bounded proofs."""

import argparse
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
EXAMPLES = (
    ("b_sum",),
    ("b_memcpy",),
    ("b_mul", "--no-a", "--no-carry"),
    ("test",),
    ("test", "--mul"),
    ("mul", "--mul"),
    ("m32", "--mul"),
)


def check(*args):
    print("\n" + " ".join(args), flush=True)
    result = subprocess.run([sys.executable, *args], cwd=ROOT)
    if result.returncode:
        sys.exit(result.returncode)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--all", action="store_true", help="also run Yosys CXXRTL and SAT checks")
    args = parser.parse_args()
    check("verify/test_asm.py")
    for name, *flags in EXAMPLES:
        check("tools/runsim.py", f"examples/asm/{name}.miser16", *flags)
    if args.all:
        check("verify/fuzz.py", "5", "3000", "1")
        check("verify/formal.py")
    print("\nAll checks passed.")


if __name__ == "__main__":
    main()
