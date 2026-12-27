#!/usr/bin/env python3
"""Summarize the counterexample in a failed Yosys SAT log, one row per cycle."""

import argparse
from collections import defaultdict
from pathlib import Path
import re


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    steps = defaultdict(dict)
    with args.log.open() as log:
        for line in log:
            # The SAT table gives time, signal name, decimal, hex and binary.
            match = re.match(r"\s+(\d+)\s+\\(\S+)\s+(\S+)\s+\S+\s+\S+", line)
            if match:
                tick, signal, value = match.groups()
                steps[int(tick)][signal] = value
    if not steps:
        print("No counterexample table in this log.")
        return
    print("Step  Reset  PC  Word     T  Ready  Failed checks")
    for tick, row in sorted(steps.items()):
        bad = [key for key, value in row.items() if key.startswith("c_") and value == "0"]
        instruction = row.get("i_data", "?")
        if instruction.isdigit():
            instruction = f"{int(instruction):04x}"
        print(
            f"{tick:4}  {row.get('rst', '?'):>5}  {row.get('pc_s', '?'):>2}  {instruction:>4} {row.get('T_s', '?'):>5}  "
            f"{row.get('io_ready_in', '?'):>5}  {', '.join(bad)}"
        )


if __name__ == "__main__":
    main()
