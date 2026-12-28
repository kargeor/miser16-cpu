"""Build pinned CoreMark inputs and run both seed sets on six RTL configurations."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

import machxo2 as bench

PORT = Path("bench/cm")
OUT = Path("build/cm")
REVISION = "96a71e474305e2ba177bcc5427a46f5429582bc8"
# Only the benchmark itself comes from upstream. Check each file before use.
INPUTS = {
    "core_list_join.c": "b45f6729eccd064f9b8c5b73e2f3edea174baaa6600ab62b6632860589d52c0c",
    "core_main.c": "e2e217125801398631a3f9ff9d37c54b74117172fe266ca7dc5f7d51340a2365",
    "core_matrix.c": "ecdff717b5a5c4907d221a606760e25499899cbf617582c05d40db71c91351e4",
    "core_state.c": "f4b84bb0a3452c45a4daa664ab502bfdccbd31cb57d93e9ac490c60937717a4e",
    "core_util.c": "12844bc66b19597a0e028436c14cd40f8fda9bc022d9516d9f5d7f2354e34ad9",
    "coremark.h": "47c007642880608648eb69ff37b74c232440af1aae3e0e26deebb5db0a715497",
}
# Each pair of RISC-V cores runs the same executable, including startup.
TARGETS = {"rv32i": ("SERV", "QERV"), "rv32ic": ("SERV_C", "QERV_C"),
           "miser": ("Miser",), "mul": ("MiserMul",)}
PROFILES = ("standard", "size")
GUIDED_LIMIT = 5398  # Last whole instruction below the 5,400-byte RV32IC image.
# Performance-seed ticks at commit bec21e3, for 4 and 8 iterations respectively.
# Compare integers so rounding the published rates cannot mask a regression.
MAX_TICKS = {"size": {"Miser": 12_873_970, "MiserMul": 14_353_859},
             "guided": {"Miser": 11_358_196, "MiserMul": 12_463_235}}
# Expected 2K seed, list, matrix and state checksums, then the final
# accumulator for four or eight iterations, verified on both ISAs.
CHECKS = {
    "performance": (["e9f5", "e714", "1fd7", "8e3a"], {4: "9f95", 8: "ccd1"}),
    "validation": (["18f2", "e3c1", "0747", "8d84"], {4: "19d9", 8: "5950"}),
}


def sources():
    directory = Path(os.environ.get("COREMARK", "build/eembc-coremark"))
    if "COREMARK" not in os.environ and not directory.exists():
        bench.run(["git", "clone", "-q", "--no-checkout", "https://github.com/eembc/coremark.git", directory])
        bench.run(["git", "-C", directory, "checkout", "-q", "--detach", REVISION])
    if (directory / "core_portme.h").exists():
        sys.exit(f"Remove the local port override from {directory} or select another COREMARK directory")
    files = []
    for name, digest in INPUTS.items():
        path = directory / name
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            sys.exit(f"Expected unmodified {path} from CoreMark {REVISION}")
        if path.suffix == ".c":
            files.append(path)
    return ["-I", PORT, "-I", directory, *files, PORT / "core_portme.c"]


def simulator(cpu):
    obj = OUT / "sim" / cpu
    obj.mkdir(parents=True, exist_ok=True)
    width = bench.CORES[cpu]
    rtl = bench.MISER + (bench.sources(cpu) if width else [])
    bench.run(["verilator", "--cc", "--exe", "--build", "--top-module", "sim",
               "-Wno-fatal", "-Wno-lint", "-O3", "-CFLAGS", "-O2", "--Mdir", obj,
               f"-GKIND={width}", f"-GMUL={int(cpu == 'MiserMul')}",
               f"-GCOMPRESSED={int(cpu.endswith('_C'))}", PORT / "sim.v", *rtl,
               (PORT / "main.cpp").resolve()], obj / "build.log")
    print(f"Built {bench.label(cpu)} RTL", flush=True)
    return (obj / "Vsim").resolve()


def rv_image(folder, target, flags, common, prefix):
    elf = folder / "program.elf"
    bench.run([prefix + "gcc", f"-march={target}", "-mabi=ilp32", "-ffreestanding",
               "-nostartfiles", "-nostdlib", "-Wl,--build-id=none", "-T", PORT / "memory.ld",
               PORT / "boot.S", *flags, *common, "-lgcc", "-o", elf], folder / "compile.log")
    sections = bench.run([prefix + "size", "-A", elf], folder / "sections.log")
    text = re.search(r"^\.text\s+(\d+)\s+0\s*$", sections, re.M)
    listing = bench.run([prefix + "objdump", "-d", "-M", "no-aliases", elf], folder / "code.lst")
    compressed = bool(re.search(r"^\s*[0-9a-f]+:\s+[0-9a-f]{4}\s+c\.", listing, re.M))
    if not text or not int(text[1]) or compressed != (target == "rv32ic"):
        sys.exit(f"Unexpected text section or instruction encoding in {elf}")
    binary = folder / "image.bin"
    bench.run([prefix + "objcopy", "-O", "binary", elf, binary])
    image = binary.read_bytes()
    if not 0 < len(image) <= 65536:
        sys.exit(f"RV32 image does not fit in simulated memory: {elf}")
    words = struct.unpack("<16384I", image.ljust(65536, b"\0"))
    (folder / "program.hex").write_text("".join(f"{word:08x}\n" for word in words))
    return int(text[1])


def miser_image(folder, flags, common):
    bench.run(["compiler/miser16cc", "--byte-sizeof", "--pw", "12", "--aw", "12",
               *common, *flags, "-o", folder / "program", "--run", "50000000"], folder / "model.log")
    program = folder / "program.hex"
    words = program.read_text().splitlines()
    data = (folder / "program.data.hex").read_text().splitlines()
    if not 0 < len(words) <= 4096 or len(data) != 4096:
        sys.exit(f"Invalid Miser memory image in {folder}")
    (folder / "program.data.hex").replace(folder / "data.hex")
    program.write_text("\n".join(words) + "\n" + "0000\n" * (4096 - len(words)))
    return 2 * len(words)


def firmware(job, inputs, prefix):
    profile, target, mode = job
    folder = OUT / profile / target / mode
    folder.mkdir(parents=True, exist_ok=True)
    iterations = 8 if target == "mul" else 4
    if target.startswith("rv"):
        flags = ["-Os" if profile == "size" else "-O3"]
    else:
        flags = ["-O1"]
        if profile != "standard":
            flags.append("--compact")
        if target == "mul":
            flags.append("--mul")
    options = flags.copy()
    if profile in ("train", "guided"):
        # Keep the final flags string in both passes. Even the length of
        # this string can change the addresses of objects in data RAM.
        counts = OUT / "train" / target / "validation.prof"
        flags += ["--profile", counts.name, "--max-bytes", str(GUIDED_LIMIT)]
        if profile == "train":
            options += ["--write-profile", counts]
        else:
            options += ["--profile", counts, "--max-bytes", str(GUIDED_LIMIT)]
    common = [f"-DITERATIONS={iterations}", f"-D{mode.upper()}_RUN=1",
              '-DCOMPILER_FLAGS="' + " ".join(flags) + '"', *inputs]
    if target.startswith("rv"):
        size = rv_image(folder, target, flags, common, prefix)
    else:
        size = miser_image(folder, options, common)
        if profile == "guided" and size > GUIDED_LIMIT:
            sys.exit(f"Code budget exceeded in {folder}")
    return dict(iterations=iterations, code_bytes=size, flags=" ".join(flags))


def verify(log, mode, iterations, model=None):
    uart, _, halt = log.partition("\nHALT ")
    exit_code = re.fullmatch(r"cycles=(\d+) status=0", halt)
    if not exit_code or "Correct operation validated." not in uart or "ERROR" in uart:
        raise ValueError("missing successful exit or validation")
    if not uart.startswith(f"2K {mode} run"):
        raise ValueError("wrong data set")
    if model is not None:
        expected = re.search(r"(2K .*?)halted after (\d+) cycles, T = 0$", model, re.S)
        if not expected or expected[1].strip() != uart.strip() or expected[2] != exit_code[1]:
            raise ValueError("Miser model and RTL disagree on output or elapsed clocks")
    initial, final = CHECKS[mode]
    crcs = re.findall(r"^(?:seedcrc|\[0\]crc\w+)\s+: 0x([0-9a-f]+)$", uart, re.M)
    if crcs != initial + [final[iterations]]:
        raise ValueError(f"unexpected {mode} CRCs {crcs}")
    if not re.search(rf"^Iterations +: {iterations}$", uart, re.M):
        raise ValueError("incorrect iteration count")
    ticks = re.search(r"^Total ticks +: (\d+)$", uart, re.M)
    if not ticks or not 10_000_000 <= int(ticks[1]) < int(exit_code[1]):
        raise ValueError("invalid timing or less than 10 simulated seconds")
    return dict(ticks=int(ticks[1]), crcs=crcs)


def simulate(job, images, simulators):
    profile, target, cpu, mode = job
    folder = OUT / profile / target / mode
    log = folder / f"{cpu}.log"
    image = images[profile, target, mode]
    uart = bench.run([simulators[cpu]], log, cwd=folder)
    model = None if bench.CORES[cpu] else (folder / "model.log").read_text().strip()
    try:
        result = verify(uart, mode, image["iterations"], model)
    except ValueError as error:
        sys.exit(f"{log}: {error}\n{uart[-900:]}")
    print(f"PASS {profile} {bench.label(cpu)} {mode} ({result['ticks']:,} ticks)", flush=True)
    return {**image, **result}


def measure(guided=False):
    os.chdir(bench.ROOT)
    os.environ["LC_ALL"] = "C"
    OUT.mkdir(parents=True, exist_ok=True)
    for filename in ("summary.md", "results.json"):
        (OUT / filename).unlink(missing_ok=True)
    inputs = sources()
    bench.run(["make", "-C", "compiler", "miser16cc"], OUT / "compiler.log")
    report = dict(revision=bench.run(["git", "rev-parse", "HEAD"]), coremark=REVISION,
                  compiler=bench.run(["compiler/miser16cc", "--version"]),
                  simulator=bench.run(["verilator", "--version"]), profiles={})
    if guided:
        prefix = None
        targets = ("miser", "mul")
        profiles = (*PROFILES, "guided")
        report.update(training="validation", max_bytes=GUIDED_LIMIT)
    else:
        default = "riscv-none-elf-" if shutil.which("riscv-none-elf-gcc") else "riscv64-unknown-elf-"
        prefix = os.environ.get("RVCC", default)
        report.update(serv=bench.fetch_serv(), gcc=bench.run([prefix + "gcc", "--version"]).splitlines()[0])
        targets, profiles = TARGETS, PROFILES
    cpus = [cpu for target in targets for cpu in TARGETS[target]]
    builds = [(p, t, m) for p in profiles for t in targets for m in CHECKS]
    runs = [(p, t, cpu, m) for p, t, m in builds for cpu in TARGETS[t]]
    with ThreadPoolExecutor(min(bench.hdl.JOBS, 4)) as pool:
        simulators = dict(zip(cpus, pool.map(simulator, cpus)))
        if guided:
            # Finish training before compiling either measured seed set.
            for target in targets:
                job = ("train", target, "validation")
                image = firmware(job, inputs, prefix)
                simulate(("train", target, TARGETS[target][0], "validation"), {job: image}, simulators)
        images = dict(zip(builds, pool.map(lambda job: firmware(job, inputs, prefix), builds)))
        if guided:
            for target in targets:
                code = OUT / "guided" / target
                if (code / "performance/program.hex").read_bytes() != (code / "validation/program.hex").read_bytes():
                    sys.exit(f"Seed sets produced different profiled code for {target}")
        results = pool.map(lambda job: simulate(job, images, simulators), runs)
        for (profile, target, cpu, mode), result in zip(runs, results):
            by_cpu = report["profiles"].setdefault(profile, {})
            by_cpu.setdefault(cpu, {})[mode] = result
    for profile, rows in report["profiles"].items():
        if profile in MAX_TICKS:
            for cpu, limit in MAX_TICKS[profile].items():
                perf = rows[cpu]["performance"]
                if perf["code_bytes"] > GUIDED_LIMIT or perf["ticks"] > limit:
                    sys.exit(f"{profile} {cpu} exceeded {GUIDED_LIMIT} bytes or {limit} ticks")
        for row in rows.values():
            perf = row["performance"]
            rate = perf["iterations"] * 1_000_000 / perf["ticks"]
            row.update(per_mhz=rate, at_25_mhz=rate * 25)
        if not guided:
            for row in rows.values():
                row["vs_serv"] = row["per_mhz"] / rows["SERV"]["per_mhz"]
    return report


def profile_summary(report):
    lines = [
        "## CoreMark® with profile-guided inlining", "",
        f"Base commit `{report['revision']}` · CoreMark `{report['coremark']}`", "",
        f"{report['compiler']} · {report['simulator']}", "",
        f"The guided builds use validation counts and a {report['max_bytes']:,}-byte code limit. "
        "Both seed sets passed in the model and RTL with identical instruction images. "
        "Throughput uses only the performance input.", "",
        "| CPU | Build | Code bytes | Iterations | Performance ticks | Validation ticks | CoreMark/MHz | vs compact |",
        "|---|---|---:|---:|---:|---:|---:|---:|",
    ]
    for cpu, base in report["profiles"]["size"].items():
        for key, name in (("standard", "Standard"), ("size", "Compact"), ("guided", "Guided")):
            row = report["profiles"][key][cpu]
            perf = row["performance"]
            gain = row["per_mhz"] / base["per_mhz"] - 1
            lines.append(f"| {bench.label(cpu)} | {name} | {perf['code_bytes']:,} | {perf['iterations']} "
                         f"| {perf['ticks']:,} | {row['validation']['ticks']:,} | {row['per_mhz']:.6f} | {gain:+.1%} |")
    lines += ["", "Unofficial RTL simulation. CoreMark is a registered trademark of EEMBC."]
    return "\n".join(lines) + "\n"


def summary(report):
    lines = [
        "## CoreMark® in RTL simulation", "",
        f"Revision `{report['revision']}` · CoreMark `{report['coremark']}` · SERV `{report['serv']}`", "",
        f"{report['compiler']} · {report['gcc']} · {report['simulator']}", "",
        "Both 2K seed sets passed. One context, static allocation, no profiling, "
        "1 MHz simulated core and memory clocks. Each tick is one cycle.", "",
        "Throughput is relative to SERV in the same table. The 25 MHz score is a projection. "
        "The larger memories do not fit the MachXO2-1200 benchmark system.",
    ]
    for profile, rows in report["profiles"].items():
        lines += ["", "### " + ("Standard" if profile == "standard" else "Size optimized"), "",
                  "| CPU | Options | Code bytes | Iterations | Performance ticks | Validation ticks "
                  "| CoreMark/MHz | At 25 MHz | vs SERV |",
                  "|---|---|---:|---:|---:|---:|---:|---:|---:|"]
        for cpu, row in rows.items():
            perf = row["performance"]
            lines.append(f"| {bench.label(cpu)} | `{perf['flags']}` | {perf['code_bytes']:,} "
                         f"| {perf['iterations']} | {perf['ticks']:,} | {row['validation']['ticks']:,} "
                         f"| {row['per_mhz']:.6f} | {row['at_25_mhz']:.3f} | {row['vs_serv']:.2f}× |")
    lines += ["", "Unofficial results. CoreMark is a registered trademark of EEMBC."]
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile-guided", action="store_true", help="Run the separate Miser inlining experiment")
    guided = parser.parse_args().profile_guided
    if guided:
        OUT = Path("build/cm-profile")
    results = measure(guided)
    markdown = profile_summary(results) if guided else summary(results)
    (OUT / "results.json").write_text(json.dumps(results, indent=2, allow_nan=False) + "\n")
    (OUT / "summary.md").write_text(markdown)
    print(markdown)
