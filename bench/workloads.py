"""Compile shared C workloads and time them on the comparison harness."""

import os
import re
import shutil
import struct
import sys
import zlib

# CRC-16/MODBUS and CRC-32/ISO-HDLC of bytes 0..255. Sum modulo 2**32.
ANSWERS = {
    "CRC16": "de6c",
    "CRC32": f"{zlib.crc32(bytes(range(256))):08x}",
    "SUM32": f"{sum(0x13876543 + i * 0x9e3779b9 for i in range(128)) & 0xffffffff:08x}",
}


def compile_images(run, directory, name, prefix):
    directory.mkdir(exist_ok=True)
    source = "bench/workload.c"
    flags = ["-O2", "-D" + name]
    run(["compiler/miser16cc", *flags, source, "-o", directory / "miser"], directory / "compile-miser.log")
    # Each workload has one leaf entry point and initializes all of its own
    # data. No startup or library code. Both RV widths load this exact binary.
    elf = directory / "rv.elf"
    run([prefix + "gcc", *flags, "-march=rv32i", "-mabi=ilp32", "-ffreestanding", "-nostdlib",
         "-nostartfiles", "-Wl,--build-id=none,-Ttext=0,-Tdata=0x100,-e,main,-z,max-page-size=256",
         source, "-o", elf], directory / "compile-rv.log")
    listing = run([prefix + "objdump", "-fhd", elf], directory / "rv.lst")
    if "start address 0x00000000" not in listing or not re.search(r"\.bss\s+00000200\s+00000100\b", listing):
        sys.exit(f"Unexpected entry point or sample buffer. Check {directory}/rv.lst")
    run([prefix + "objcopy", "-O", "binary", "-j", ".text", elf, directory / "rv.bin"])
    rv = (directory / "rv.bin").read_bytes()
    code = directory / "miser.hex"
    words = code.read_text().splitlines()
    if not 0 < len(words) <= 512 or not 0 < len(rv) <= 1024 or len(rv) % 4:
        sys.exit(f"Invalid instruction image size for {name}")
    with code.open("a") as image:
        image.write("0000\n" * (512 - len(words)))
    halves = struct.unpack("<512H", rv.ljust(1024, b"\x00"))
    (directory / "rv.hex").write_text("".join(f"{word:04x}\n" for word in halves))
    return dict(answer=ANSWERS[name], miser_bytes=len(words) * 2, rv_bytes=len(rv), cycles={})


def benchmark(results, pool, run, out, rtl, cores):
    default = "riscv-none-elf-" if shutil.which("riscv-none-elf-gcc") else "riscv64-unknown-elf-"
    prefix = os.getenv("RVCC", default)
    if not shutil.which(prefix + "gcc"):
        sys.exit("Set RVCC to the RV32I GCC tool prefix or use make compare-area")
    run(["make", "-s", "-C", "compiler", "miser16cc"], out / "compiler.log")
    results["cc"] = run(["compiler/miser16cc", "--version"])
    results["rvcc"] = run([prefix + "gcc", "--version"]).splitlines()[0]
    for core, kind in cores.items():
        run(["iverilog", "-g2012", "-s", "workload_tb", f"-Pworkload_tb.KIND={kind}",
             "-o", out / core / "sim", *rtl, "bench/workload_tb.sv"], out / core / "iverilog.log")

    def simulate(job):
        core, name = job
        directory = out / name
        answer = ANSWERS[name]
        command = ["vvp", f"../{core}/sim", "+expected=" + answer]
        if len(answer) == 8:
            command.append("+wide")
        log = run(command, directory / ("sim-" + core + ".log"), cwd=directory)
        match = re.fullmatch(r"PASS start=(\d+) stop=(\d+) cycles=(\d+) result=([0-9a-f]+)", log)
        if not match or int(match[4], 16) != int(answer, 16) or int(match[2]) - int(match[1]) != int(match[3]):
            sys.exit(f"Invalid result for {name} on {core}: {log}")
        return int(match[3])

    rows = {name: compile_images(run, out / name, name, prefix) for name in ANSWERS}
    print("Timing C workloads on the same RTL", flush=True)
    jobs = [(core, name) for core in cores for name in ANSWERS]
    for (core, name), ticks in zip(jobs, pool.map(simulate, jobs)):
        rows[name]["cycles"][core] = ticks
    results["workloads"] = rows
