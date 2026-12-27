"""Route the 25 MHz timing example or build the three-pin MachXO2 image."""

import argparse
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys

DEVICE = "LCMXO2-1200HC-6TG100C"
SEED = 1


def tool(variable, name, alternative=None, prefer_wasm=False):
    command = os.environ.get(variable)
    candidates = [name, alternative or "yowasp-" + name]
    if prefer_wasm:
        candidates.reverse()
    for candidate in [command] if command else candidates:
        executable = shutil.which(candidate)
        if executable:
            return executable
    sys.exit(f"Cannot find {command or name}. Set {variable} or install fpga/machxo2/requirements.txt.")


def check_ram(out, top):
    # The first pop after a push depends on same-port forwarding. Mapping
    # the RAM to flip-flops or changing its write mode must fail this build.
    design = json.loads((out / "mapped.json").read_text())
    cells = design["modules"][top]["cells"]
    blocks = {name: cell["parameters"] for name, cell in cells.items() if cell["type"] == "DP8KC"}
    data = [name for name in blocks if ".dmem." in name]
    if len(data) != 2 or sum(".cmem." in name for name in blocks) != 1:
        sys.exit(f"Expected one instruction and two data RAM blocks, found {list(blocks)}")
    for name in data:
        for port in ("A", "B"):
            if blocks[name].get("WRITEMODE_" + port) != "WRITETHROUGH":
                sys.exit(f"{name} port {port} is not write-first")


def summarize(out, nextpnr_version, route_ok, clock_mhz, board):
    stats = json.loads((out / "stats.json").read_text())
    cells = stats["design"]["num_cells_by_type"]
    report = json.loads((out / "report.json").read_text())
    usage = report["utilization"]
    if len(report["fmax"]) != 1:
        sys.exit("Expected one timed system clock in the nextpnr report")
    clock, timing = next(iter(report["fmax"].items()))
    fmax = timing["achieved"]
    # nextpnr rounds the derived oscillator period to picoseconds.
    if (
        not math.isclose(timing["constraint"], clock_mhz, rel_tol=1e-4)
        or not math.isfinite(fmax)
        or fmax <= 0
    ):
        sys.exit(f"Unexpected timing result for {clock}: {timing}")

    # Exclude asynchronous I/O paths and the unused RAM clock tied to ground.
    paths = [p["path"] for p in report["critical_paths"] if p["from"] == p["to"] == "posedge " + clock]
    if len(paths) != 1 or not paths[0]:
        sys.exit(f"No synchronous critical path for {clock}")
    path = paths[0]
    start, end = path[0]["from"], path[-1]["to"]
    delay = sum(step["delay"] for step in path)
    routing = sum(step["delay"] for step in path if step["type"] == "routing")
    slack = 1000 / clock_mhz - delay
    # Leave room for the fast end of the commercial oscillator tolerance.
    minimum = 26 if board else clock_mhz
    passed = route_ok and fmax >= minimum and slack >= 0
    title = "Three-pin case swap" if board else "UART and LED SoC"

    lines = [
        f"## Miser 16 CPU · {title} · `{DEVICE}`",
        "",
        f"**{'PASS' if passed else 'FAIL'}** at {clock_mhz} MHz · "
        f"Post-route Fmax **{fmax:.2f} MHz** · Setup slack **{slack:+.2f} ns**",
        "",
        "| Resource | Used | Available | Utilization |",
        "|---|---:|---:|---:|",
    ]
    for label, key in (
        ("Packed logic sites", "TRELLIS_COMB"),
        ("Flip-flops", "TRELLIS_FF"),
        ("Block RAMs", "DP8KC"),
        ("Clock buffers", "DCCA"),
    ):
        used, available = usage[key]["used"], usage[key]["available"]
        lines.append(f"| {label} | {used} | {available} | {used / available:.1%} |")

    lines.extend(
        [
            "",
            f"Before packing, Yosys mapped **{cells['LUT4']} LUT4s** and {cells['CCU2D']} carry cells. "
            f"The design uses {usage['TRELLIS_IO']['used']} I/O pins.",
            "",
            f"**Critical path** · `{start['cell']}.{start['port']}` → `{end['cell']}.{end['port']}`  ",
            f"{delay:.3f} ns total, including {routing:.3f} ns routing.",
            "",
            "Both ports of both data RAM blocks passed the write-first check.",
            (
                "All three pins are fixed. Required Fmax is 26 MHz for oscillator margin."
                if board
                else "Only the clock pin is fixed. Timing covers internal paths only."
            ),
            "",
            f"{stats['creator'].split(' (')[0]} · {nextpnr_version} · Seed {SEED}",
        ]
    )
    summary = "\n".join(lines) + "\n"
    (out / "summary.md").write_text(summary, encoding="utf-8")
    print(summary)
    return passed


def ram_images(config):
    # Trellis writes one section per physical RAM. Instruction bits can be
    # permuted by synthesis, so compare the routed words with the decoded ones.
    return sorted(section.split() for section in config.split("\n\n") if section.startswith(".bram_init "))


def pack(out, nextpnr):
    # The MachXO2 YoWASP package renames the two Project Trellis utilities.
    wasm = Path(nextpnr).name.startswith("yowasp-")
    packer = tool("ECPPACK", "ecppack", "yowasp-xo2pack", wasm)
    unpacker = tool("ECPUNPACK", "ecpunpack", "yowasp-xo2unpack", wasm)
    config = out / "minimal.config"
    candidate = out / "candidate.bit"
    decoded = out / "decoded.config"
    repacked = out / "repacked.bit"
    with (out / "pack.log").open("w") as log:
        for command in (
            [packer, config, candidate],
            [unpacker, candidate, decoded],
            [packer, decoded, repacked],
        ):
            if subprocess.run(command, stdout=log, stderr=subprocess.STDOUT).returncode:
                sys.exit(f"Bitstream check failed. See {out}/pack.log")

    # Config text can change order on unpacking. Compare the encoded bytes
    # and check that the image contains the oscillator and initialized RAMs.
    image = decoded.read_text()
    if candidate.read_bytes() != repacked.read_bytes():
        sys.exit("Bitstream changed after unpacking and repacking")
    if f".comment Part: {DEVICE}" not in image or ".variant LCMXO2-1200HC" not in image:
        sys.exit("Unexpected bitstream target")
    if "enum: OSCH.MODE OSCH" not in image or "enum: OSCH.NOM_FREQ 24.18" not in image:
        sys.exit("Expected the internal 24.18 MHz oscillator")
    blocks = ram_images(image)
    if len(blocks) != 3 or blocks != ram_images(config.read_text()) or image.count("WRITETHROUGH") != 4:
        sys.exit("RAM contents or write modes did not survive packing")
    target = out / "swapcase.bit"
    candidate.replace(target)
    repacked.unlink()
    print(f"Verified {target} ({target.stat().st_size} bytes)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--bitstream", action="store_true", help="build the fully constrained three-pin design"
    )
    board = parser.parse_args().bitstream
    design = "minimal" if board else "hello"
    clock_mhz = 24.18 if board else 25
    out = Path("build/bitstream" if board else "build/synth")
    out.mkdir(parents=True, exist_ok=True)
    yosys = tool("YOSYS", "yosys")
    nextpnr = tool("NEXTPNR", "nextpnr-machxo2")
    banner = subprocess.check_output([nextpnr, "--version"], stderr=subprocess.STDOUT, text=True)
    version = banner.strip().splitlines()[-1].split("Version ")[-1].rstrip(")")
    print(f"Mapping the UART SoC for {DEVICE}", flush=True)
    subprocess.run([yosys, "-q", "-l", out / "yosys.log", "-s", f"fpga/machxo2/{design}.ys"], check=True)
    check_ram(out, "machxo2_" + design)
    command = [
        nextpnr,
        "--device",
        DEVICE,
        "--json",
        out / "mapped.json",
        "--lpf",
        f"fpga/machxo2/{design}.lpf",
        "--freq",
        str(clock_mhz),
        "--seed",
        str(SEED),
        "--report",
        out / "report.json",
    ]
    if board:
        command.extend(["--textcfg", out / "minimal.config", "--write", out / "routed.json"])
    else:
        command.append("--lpf-allow-unconstrained")
    log = out / "nextpnr.log"
    with log.open("w") as output:
        result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
    # nextpnr still writes useful timing data when it misses the target.
    if not (out / "report.json").exists() or not summarize(
        out, version, result.returncode == 0, clock_mhz, board
    ):
        print(log.read_text()[-3000:], file=sys.stderr)
        sys.exit(f"Place and route failed. See {log}")
    if board:
        pack(out, nextpnr)
    print(f"Reports and logs are in {out}/")


if __name__ == "__main__":
    main()
