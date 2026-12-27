#!/usr/bin/env python3
"""Assemble a program and check the Verilog CPU against the Python ISA model."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import miser16asm

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "verify"))
from spec_model import Model, Reserved, Stop


def check_word(name, bits, expected):
    """An unknown RTL bit is acceptable only where the ISA leaves it undefined."""
    value, mask = expected
    known = int("".join("1" if bit in "01" else "0" for bit in bits), 2)
    actual = int(bits.replace("x", "0").replace("z", "0"), 2)
    if mask & (~known | (actual ^ value)):
        raise ValueError(f"{name}: expected 0x{value:04x} with mask 0x{mask:04x}, got {bits}")


def compare(trace, program, data, options):
    model = Model(program, data, options)
    model.step(0, rst=True)
    stores = []
    cycle = 0
    halted = False
    for line in trace.splitlines():
        if line.startswith("TIMEOUT "):
            raise ValueError(f"no self-jump within {cycle} cycles")
        if line.startswith("HALT "):
            if halted and line == f"HALT {cycle} {model.pc}":
                return cycle, stores
            raise ValueError(f"unexpected end of execution: {line}")
        if not line.startswith("TRACE "):
            continue

        cycle += 1
        pc = model.pc
        if halted or pc >= len(program):
            raise ValueError(f"cycle {cycle}: execution outside the program at PC {pc}")
        _, number, current, fetch, swe, sa, sw, mwe, ma, mw, io = line.split()
        try:
            if number != str(cycle) or current != str(pc):
                raise ValueError(f"RTL reported cycle {number}, PC {current}")
            # Port 1 always presents the old top of stack as its write data.
            check_word("T", sw, model.T)
            halted = program[pc] == pc  # unconditional jump to its own address
            state = model.step(cycle)
            if fetch != str(state["pc"]):
                raise ValueError(f"next PC should be {state['pc']}, got {fetch}")
            if model.counts["reserved_access"]:
                raise ValueError("reserved memory access")
            if state["io"] or io != "0":
                raise ValueError("I/O is unsupported in this RAM-only testbench")

            # Port 1 writes the data stack. Port 2 writes the return stack and
            # user data. Compare both, including simultaneous writes.
            writes = {}
            for address, word in state["writes"]:
                port = 1 if address >= model.DS(0) else 2
                writes[port] = (address, word)
                if not model.in_stack_area(address):
                    stores.append((address, word))
            for port, enable, addr, bits in ((1, swe, sa, sw), (2, mwe, ma, mw)):
                if enable != str(int(port in writes)):
                    raise ValueError(f"port {port}: unexpected write enable {enable}")
                if port in writes:
                    expected, word = writes[port]
                    if addr != str(expected):
                        raise ValueError(f"port {port}: expected write to {expected}, got {addr}")
                    check_word(f"RAM[{addr}]", bits, word)
        except (Reserved, Stop, ValueError) as error:
            raise ValueError(f"cycle {cycle}, PC {pc}: {error}") from error
    raise ValueError("RTL trace ended without a self-jump")


def run(args):
    options = dict(
        miser16asm.DEFAULT_OPTS,
        PW=args.pw,
        AW=args.aw,
        MUL=int(args.mul),
        HAS_A=int(not args.no_a),
        HAS_CARRY=int(not args.no_carry),
    )
    program, data, _ = miser16asm.assemble(args.source.read_text(), options)
    if not program:
        raise ValueError("empty program")
    if any(not 0 <= addr < 1 << args.aw for addr in data):
        raise ValueError(f"data image does not fit in {1 << args.aw} words")

    build = ROOT / "build" / "runsim"
    build.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build) as directory:
        work = Path(directory)
        code = program + [0] * ((1 << args.pw) - len(program))
        (work / "code.hex").write_text("".join(f"{word:04x}\n" for word in code))
        (work / "data.hex").write_text(
            "".join(f"{data.get(addr, 0):04x}\n" for addr in range(1 << args.aw))
        )
        params = [f"-Ptb.{key}={options[key]}" for key in ("PW", "AW", "MUL", "HAS_A", "HAS_CARRY")]
        subprocess.run(
            [
                "iverilog",
                "-g2001",
                "-s",
                "tb",
                *params,
                "-o",
                "sim",
                ROOT / "miser16cpu.v",
                ROOT / "tools/tb.v",
            ],
            cwd=work,
            check=True,
        )
        cmd = ["vvp", "sim", f"+limit={args.limit}"]
        if args.vcd:
            cmd.append("+vcd")
        result = subprocess.run(cmd, cwd=work, check=True, stdout=subprocess.PIPE, text=True)
        if args.vcd:
            wave = build / (args.source.stem + ".vcd")
            shutil.copyfile(work / "trace.vcd", wave)
            print(f"Waveform: {wave.relative_to(ROOT)}")

    cycles, stores = compare(result.stdout, program, data, options)
    print(
        f"{len(program)} instruction word{'s' if len(program) != 1 else ''}, "
        f"{cycles} cycle{'s' if cycles != 1 else ''}, "
        f"{len(stores)} data store{'s' if len(stores) != 1 else ''}"
    )
    for addr, (value, mask) in stores[-8:]:
        display = str(value) if mask == 0xFFFF else f"0x{value:04x} (mask 0x{mask:04x})"
        print(f"RAM[{addr}] = {display}")
    print("MATCH")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="assembly file ending in a jump to itself")
    parser.add_argument("--mul", action="store_true", help="enable the hardware multiplier")
    parser.add_argument("--no-a", action="store_true", help="disable the address register")
    parser.add_argument("--no-carry", action="store_true", help="disable the carry flag")
    parser.add_argument("--pw", type=int, choices=range(9, 13), default=9)
    parser.add_argument("--aw", type=int, choices=range(9, 17), default=9)
    parser.add_argument(
        "--limit", type=int, default=100000, help="maximum execution cycles (default 100000)"
    )
    parser.add_argument("--vcd", action="store_true", help="save a waveform in build/runsim/")
    args = parser.parse_args()
    if not 1 <= args.limit <= 2147483646:
        parser.error("--limit must be a positive cycle count below 2147483647")
    for tool in ("iverilog", "vvp"):
        if not shutil.which(tool):
            sys.exit(f"Missing {tool}. Install Icarus Verilog and add its bin directory to PATH.")
    try:
        run(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"FAIL: {error}")


if __name__ == "__main__":
    main()
