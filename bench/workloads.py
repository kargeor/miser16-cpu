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

    def compile_miser(label, *options):
        run(["compiler/miser16cc", *flags, *options, source, "-o", directory / label],
            directory / f"compile-{label}.log")
        # Each line is one 16-bit instruction. Count before filling the loader image.
        code = directory / f"{label}.hex"
        words = len(code.read_text().splitlines())
        if not 0 < words <= 512:
            sys.exit(f"Invalid instruction image size for {name} ({label})")
        with code.open("a") as image:
            image.write("0000\n" * (512 - words))
        return 2 * words

    def compile_rv(label, arch):
        # Each program initializes its own data. SERV and QERV load the same
        # binary for a given ISA, with no startup or library code.
        elf = directory / f"{label}.elf"
        run([prefix + "gcc", *flags, "-march=" + arch, "-mabi=ilp32", "-ffreestanding", "-nostdlib",
             "-nostartfiles", "-Wl,--build-id=none,-Ttext=0,-Tdata=0x100,-e,main,-z,max-page-size=256",
             source, "-o", elf], directory / f"compile-{label}.log")
        listing = run([prefix + "objdump", "-fhd", elf], directory / f"{label}.lst")
        if "start address 0x00000000" not in listing or not re.search(r"\.bss\s+00000200\s+00000100\b", listing):
            sys.exit(f"Unexpected entry point or sample buffer. Check {directory}/{label}.lst")
        if arch == "rv32ic" and not re.search(r"^\s*[0-9a-f]+:\s+[0-9a-f]{4}\s", listing, re.M):
            sys.exit(f"Expected compressed instructions in {directory}/{label}.lst")
        binary = directory / f"{label}.bin"
        run([prefix + "objcopy", "-O", "binary", "-j", ".text", elf, binary])
        code = binary.read_bytes()
        alignment = 2 if arch == "rv32ic" else 4
        if not 0 < len(code) <= 1024 or len(code) % alignment:
            sys.exit(f"Invalid instruction image size for {name} ({arch})")
        halves = struct.unpack("<512H", code.ljust(1024, b"\x00"))
        (directory / f"{label}.hex").write_text("".join(f"{word:04x}\n" for word in halves))
        return len(code)

    return dict(answer=ANSWERS[name], miser_bytes=compile_miser("miser"), mul_bytes=compile_miser("mul", "--mul"),
                rv_bytes=compile_rv("rv", "rv32i"), rvc_bytes=compile_rv("rvc", "rv32ic"), cycles={})


def benchmark(results, pool, run, out, sources, harness, cores):
    default = "riscv-none-elf-" if shutil.which("riscv-none-elf-gcc") else "riscv64-unknown-elf-"
    prefix = os.getenv("RVCC", default)
    if not shutil.which(prefix + "gcc"):
        sys.exit("Set RVCC to the RV32I/RV32IC GCC tool prefix or use make compare-area")
    run(["make", "-s", "-C", "compiler", "miser16cc"], out / "compiler.log")
    results["cc"] = run(["compiler/miser16cc", "--version"])
    results["rvcc"] = run([prefix + "gcc", "--version"]).splitlines()[0]
    for core, kind in cores.items():
        mul = int(core == "MiserMul")
        compressed = int(core.endswith("_C"))
        run(["iverilog", "-g2012", "-s", "workload_tb", f"-Pworkload_tb.KIND={kind}",
             f"-Pworkload_tb.MUL={mul}", f"-Pworkload_tb.COMPRESSED={compressed}",
             "-o", out / core / "sim", *sources(core), harness, "bench/workload_tb.sv"],
            out / core / "iverilog.log")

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
