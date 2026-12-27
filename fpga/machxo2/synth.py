"""Map and route the Hello World SoC from the repository root."""

import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys

DEVICE = "LCMXO2-1200HC-6TG100C"
CLOCK_MHZ = 25
SEED = 1
OUT = Path("build/synth")


def tool(variable, name):
    command = os.environ.get(variable)
    executable = shutil.which(command or name)
    if not executable and not command:
        executable = shutil.which("yowasp-" + name)
    if not executable:
        sys.exit(f"Cannot find {command or name}. Set {variable} or install fpga/machxo2/requirements.txt.")
    return executable


def check_ram():
    # The first pop after a push depends on same-port forwarding. Mapping
    # the RAM to flip-flops or changing its write mode must fail this build.
    design = json.loads((OUT / "mapped.json").read_text())
    cells = design["modules"]["machxo2_hello"]["cells"]
    blocks = {name: cell["parameters"] for name, cell in cells.items() if cell["type"] == "DP8KC"}
    data = [name for name in blocks if ".dmem." in name]
    if len(data) != 2 or sum(".cmem." in name for name in blocks) != 1:
        sys.exit(f"Expected one instruction and two data RAM blocks, found {list(blocks)}")
    for name in data:
        for port in ("A", "B"):
            if blocks[name].get("WRITEMODE_" + port) != "WRITETHROUGH":
                sys.exit(f"{name} port {port} is not write-first")


def summarize(nextpnr_version, route_ok):
    stats = json.loads((OUT / "stats.json").read_text())
    cells = stats["design"]["num_cells_by_type"]
    report = json.loads((OUT / "report.json").read_text())
    usage = report["utilization"]
    if len(report["fmax"]) != 1:
        sys.exit("Expected one timed system clock in the nextpnr report")
    clock, timing = next(iter(report["fmax"].items()))
    fmax = timing["achieved"]
    if timing["constraint"] != CLOCK_MHZ or not math.isfinite(fmax) or fmax <= 0:
        sys.exit(f"Unexpected timing result for {clock}: {timing}")

    # Exclude asynchronous I/O paths and the unused RAM clock tied to ground.
    paths = [p["path"] for p in report["critical_paths"] if p["from"] == p["to"] == "posedge " + clock]
    if len(paths) != 1 or not paths[0]:
        sys.exit(f"No synchronous critical path for {clock}")
    path = paths[0]
    start, end = path[0]["from"], path[-1]["to"]
    delay = sum(step["delay"] for step in path)
    routing = sum(step["delay"] for step in path if step["type"] == "routing")
    slack = 1000 / CLOCK_MHZ - delay
    passed = route_ok and fmax >= CLOCK_MHZ and slack >= 0

    lines = [
        f"## Miser 16 CPU · UART and LED SoC · `{DEVICE}`",
        "",
        f"**{'PASS' if passed else 'FAIL'}** at {CLOCK_MHZ} MHz · "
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
            "Only the clock pin is fixed. Timing covers internal paths only.",
            "",
            f"{stats['creator'].split(' (')[0]} · {nextpnr_version} · Seed {SEED}",
        ]
    )
    summary = "\n".join(lines) + "\n"
    (OUT / "summary.md").write_text(summary, encoding="utf-8")
    print(summary)
    return passed


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    yosys = tool("YOSYS", "yosys")
    nextpnr = tool("NEXTPNR", "nextpnr-machxo2")
    banner = subprocess.check_output([nextpnr, "--version"], stderr=subprocess.STDOUT, text=True)
    version = banner.strip().splitlines()[-1].split("Version ")[-1].rstrip(")")
    print(f"Mapping the UART SoC for {DEVICE}", flush=True)
    subprocess.run([yosys, "-q", "-l", OUT / "yosys.log", "-s", "fpga/machxo2/hello.ys"], check=True)
    check_ram()
    command = [
        nextpnr,
        "--device",
        DEVICE,
        "--json",
        OUT / "mapped.json",
        "--lpf",
        "fpga/machxo2/hello.lpf",
        "--lpf-allow-unconstrained",
        "--freq",
        str(CLOCK_MHZ),
        "--seed",
        str(SEED),
        "--report",
        OUT / "report.json",
    ]
    log = OUT / "nextpnr.log"
    with log.open("w") as output:
        result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
    # nextpnr still writes useful timing data when it misses the target.
    if not (OUT / "report.json").exists() or not summarize(version, result.returncode == 0):
        print(log.read_text()[-3000:], file=sys.stderr)
        sys.exit(f"Place and route failed. See {log}")
    print(f"Reports and logs are in {OUT}/")


if __name__ == "__main__":
    main()
