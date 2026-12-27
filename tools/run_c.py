#!/usr/bin/env python3
"""Compile C for Miser 16 and run it on the Verilog UART SoC with Icarus."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
COMPILER = ROOT / "compiler"
BUILD = ROOT / "build" / "run_c"
RTL = ("miser16cpu.v", "rtl/miser16cpu_soc.v", "examples/uart/miser16cpu_example.v", "tools/run_c_tb.sv")


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sources", nargs="+", type=Path, metavar="file.c")
    parser.add_argument("-I", action="append", default=[], metavar="DIR")
    parser.add_argument("-D", action="append", default=[], metavar="NAME[=VALUE]")
    parser.add_argument("-O", choices=list("012s"), default="1", help="optimization level (default 1)")
    parser.add_argument("--compact", action="store_true", help="share repeated code inside loops")
    parser.add_argument("--byte-sizeof", action="store_true", help="count bytes in sizeof")
    parser.add_argument("--pw", type=int, default=9, help="instruction address bits (9 to 12)")
    parser.add_argument("--aw", type=int, default=9, help="data address bits (9 to 14)")
    parser.add_argument("--spw", type=int, default=5, help="data stack address bits (default 5)")
    parser.add_argument("--rpw", type=int, default=5, help="return stack address bits (default 5)")
    parser.add_argument("--mul", action="store_true", help="enable hardware multiply")
    parser.add_argument("--no-a", action="store_true", help="disable the address register")
    parser.add_argument("--no-carry", action="store_true", help="disable the carry flag")
    parser.add_argument("--div", type=int, default=8, help="clocks per UART bit (default 8)")
    parser.add_argument("--limit", type=int, default=1_000_000, help="cycle limit (default 1000000)")
    parser.add_argument("--vcd", action="store_true", help="save a waveform in build/run_c/")
    parser.add_argument("--trace-led", action="store_true", help="report every LED change on stderr")
    rx = parser.add_mutually_exclusive_group()
    rx.add_argument("--input", metavar="TEXT", help="feed UTF-8 bytes to the UART on demand")
    rx.add_argument("--input-file", metavar="FILE", help="read UART bytes from a file or - for stdin")
    args = parser.parse_intermixed_args()
    if not 9 <= args.pw <= 12 or not 9 <= args.aw <= 14:
        parser.error("--pw must be 9 to 12 and --aw must be 9 to 14")
    if any(bits < 1 or bits > args.aw - 2 for bits in (args.spw, args.rpw)):
        parser.error("--spw and --rpw must be at least 1 and at most --aw minus 2")
    if not 4 <= args.div <= 65535:
        parser.error("--div must be 4 to 65535")
    if not 1 <= args.limit <= 2**31 - 1:
        parser.error("--limit must be 1 to 2147483647")
    return args


def build(args, work):
    # Keep the compiler and the elaborated CPU in sync, including stack placement.
    widths = {"PW": args.pw, "AW": args.aw, "SPW": args.spw, "RPW": args.rpw}
    params = dict(widths, MUL=int(args.mul), HAS_A=int(not args.no_a),
                  HAS_CARRY=int(not args.no_carry), DIV=args.div)
    flags = ["-O" + args.O, "-DUART_WAITS"]
    for name, bits in widths.items():
        flags.extend(["--" + name.lower(), str(bits)])
    for name in ("mul", "no_a", "no_carry", "compact", "byte_sizeof"):
        if getattr(args, name):
            flags.append("--" + name.replace("_", "-"))
    flags.extend("-D" + define for define in args.D)
    flags.extend("-I" + directory for directory in args.I)
    flags.extend(["-I", COMPILER / "examples"])

    subprocess.run(["make", "-s", "-C", COMPILER, "miser16cc"], check=True, stdout=sys.stderr)
    sources = [source.absolute() for source in args.sources]
    subprocess.run([COMPILER / "miser16cc", *flags, *sources, "-o", work / "prog"],
                   check=True, stdout=sys.stderr)
    # The compiler emits a full data image and only the occupied instruction words.
    code = work / "prog.hex"
    params["CODE_WORDS"] = len(code.read_text().splitlines())
    if not 0 < params["CODE_WORDS"] <= 1 << args.pw:
        sys.exit("Invalid instruction image size")
    if len((work / "prog.data.hex").read_text().splitlines()) != 1 << args.aw:
        sys.exit("Invalid data image size")
    with code.open("a") as image:
        image.write("0000\n" * ((1 << args.pw) - params["CODE_WORDS"]))
    overrides = [f"-Prun_c_tb.{name}={value}" for name, value in params.items()]
    subprocess.run(["iverilog", "-g2012", "-s", "run_c_tb", "-o", "sim", *overrides,
                    *(ROOT / name for name in RTL)], cwd=work, check=True, stdout=sys.stderr)


def simulate(args, work):
    command = ["vvp", "sim", f"+limit={args.limit}"]
    if args.vcd:
        command.append("+vcd")
    if args.trace_led:
        command.append("+trace-led")
    if args.input is not None or args.input_file is not None:
        command.append("+rx")
        if args.input is not None:
            (work / "input.bin").write_bytes(args.input.encode())
        elif args.input_file == "-":
            with (work / "input.bin").open("wb") as data:
                shutil.copyfileobj(sys.stdin.buffer, data)
        else:
            shutil.copyfile(args.input_file, work / "input.bin")

    # TX records are hex so NUL, non-ASCII bytes and newlines survive the pipe.
    partial_line = False
    with subprocess.Popen(command, cwd=work, stdout=subprocess.PIPE, text=True) as sim:
        for line in sim.stdout:
            if line.startswith("TX "):
                byte = bytes.fromhex(line[3:])
                sys.stdout.buffer.write(byte)
                sys.stdout.buffer.flush()
                partial_line = byte != b"\n"
            else:
                if partial_line and sys.stdout.isatty() and sys.stderr.isatty():
                    print(file=sys.stderr)
                partial_line = False
                sys.stderr.write(line)
    if args.vcd and (work / "run.vcd").exists():
        path = BUILD / (args.sources[0].stem + ".vcd")
        (work / "run.vcd").replace(path)
        print(f"waveform saved to {path}", file=sys.stderr)
    return sim.returncode


def main():
    args = arguments()
    BUILD.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=BUILD) as directory:
        work = Path(directory)
        build(args, work)
        return simulate(args, work)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except subprocess.CalledProcessError as error:
        sys.exit(f"{error.cmd[0]} failed with status {error.returncode}")
    except OSError as error:
        sys.exit(str(error))
