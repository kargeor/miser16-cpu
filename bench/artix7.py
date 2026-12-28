#!/usr/bin/env python3
"""Compare reloadable systems on a Cmod A7-35T, using local tools."""

from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
from statistics import median

import machxo2 as bench

OUT = bench.OUT / "xc7"
TOOLS = {"native": ("yosys", "0.63+194"), "yowasp": ("yowasp-yosys", "0.72")}
SERV_REV = bench.SERV_REV
PART = "xc7a35tcpg236-1"
CLOCK = 12
SEEDS = range(1, 11)
XDC = Path("fpga/artix7/compare.xdc")
IMAGE = "openxc7-configured:latest"


def design(name, system):
    width = bench.CORES[name]
    if system:
        files = bench.sources(name) + [bench.HARNESS]
        commands = ["read_verilog -defer " + " ".join(files),
                    f"chparam {bench.harness_options(name)} compare", "hierarchy -check -top compare"]
        if width:
            commands += ["select -assert-count 1 */m:memory",
                         'setattr -set ram_style "block" */m:memory']
        else:
            # No fetch while the loader writes. Keep same-port forwarding in dmem.
            commands += ["select -assert-count 1 */m:cmem", "setattr -set no_rw_check 1 */m:cmem",
                         'setattr -set ram_style "block" */m:cmem */m:dmem']
        return "compare", commands
    if width:
        return "serv_rf_top", [
            "read_verilog -defer " + " ".join(bench.sources(name)),
            f"chparam {bench.serv_options(name)} serv_rf_top",
            "hierarchy -check -top serv_rf_top", "select -assert-count 1 serv_rf_top/c:rf_ram",
            "expose -evert serv_rf_top/c:rf_ram",
        ]
    commands = ["read_verilog miser16cpu.v"]
    if name == "MiserMul":
        commands.append("chparam -set MUL 1 miser16cpu")
    return "miser16cpu", commands


def synthesize(job, root=OUT):
    tool, name, system = job
    out = root / tool / name
    out.mkdir(parents=True, exist_ok=True)
    label = "system" if system else "core"
    top, commands = design(name, system)
    # Preserve the RTL's mapping boundaries until after technology mapping.
    commands += [f"synth_xilinx -family xc7 -top {top} -flatten",
                 f"tee -o {out}/{label}-hier.json stat -json -top {top}",
                 "setattr -mod -unset keep_hierarchy", "flatten", "check -assert",
                 f"tee -o {out}/{label}-stats.json stat -json -top {top}"]
    if system:
        commands += ["setundef -params -zero", f"write_json {out}/system.json"]
    script = out / f"{label}.ys"
    script.write_text("\n".join(commands) + "\n")
    bench.run([TOOLS[tool][0], "-s", script], out / f"{label}.log")
    print(f"Synthesized {bench.label(name)} {label} with {tool}", flush=True)


def synth():
    if not Path("build/serv/.git").exists():
        raise SystemExit("Expected pinned local SERV checkout")
    bench.fetch_serv()
    for tool, (exe, version) in TOOLS.items():
        actual = bench.run([exe, "-V"], OUT / f"{tool}.txt").splitlines()[-1]
        if not actual.startswith("Yosys " + version + " "):
            raise SystemExit(f"Expected {version} for {exe}, found {actual}")
    bench.smoke_test()
    jobs = [(tool, name, system) for system in (True, False) for tool in TOOLS for name in bench.CORES]
    with ThreadPoolExecutor(max_workers=3) as pool:
        list(pool.map(synthesize, jobs))


def route():
    # Only the benchmark outputs and the pin map enter the offline container.
    # Run the CPUs in parallel, checking the exit status of every job.
    shutil.copyfile(XDC, OUT / "compare.xdc")
    script = r"""
        source /opt/openxc7/export.sh || exit 1
        nextpnr-xilinx --version > nextpnr.txt 2>&1 || exit 1
        grep -q '0.8.2-73-gf681eb3a' nextpnr.txt || { cat nextpnr.txt; exit 1; }
        status=0
        for tool in $4; do
            jobs=""
            for cpu in $5; do
                dir="$tool/$cpu"
                (
                    for seed in $3; do
                        nextpnr-xilinx --chipdb "/opt/openxc7/chipdb/$1.bin" \
                            --xdc compare.xdc --freq "$2" --seed "$seed" --timing-allow-fail \
                            --json "$dir/system.json" --write "$dir/routed-$seed.json" \
                            > "$dir/route-$seed.log" 2>&1 || { tail -25 "$dir/route-$seed.log"; exit 1; }
                    done
                ) &
                jobs="$jobs $!"
            done
            for job in $jobs; do wait "$job" || status=1; done
        done
        exit "$status"
    """
    print(f"Routing {len(TOOLS) * len(bench.CORES) * len(SEEDS)} builds on {PART}", flush=True)
    bench.run(["docker", "run", "--rm", "--pull=never", "--network=none", "--platform", "linux/amd64",
               "--read-only", "--tmpfs", "/tmp:rw,nosuid,nodev,size=512m", "--cap-drop", "ALL",
               "--security-opt", "no-new-privileges", "--entrypoint", "/bin/bash",
               "--mount", f"type=bind,source={OUT.resolve()},target=/work", "--workdir", "/work",
               IMAGE, "-c", script, "route", PART, str(CLOCK), " ".join(map(str, SEEDS)),
               " ".join(TOOLS), " ".join(bench.CORES)], OUT / "docker.log")


def mapped(directory, label):
    stats = json.loads((directory / f"{label}-stats.json").read_text())["design"]
    cells = Counter(stats["num_cells_by_type"])
    luts = sum(cells[f"LUT{width}"] for width in range(1, 7))
    if not luts or (label == "core" and any(k.startswith("RAM") for k in cells)):
        raise SystemExit(f"Unexpected {label} mapping in {directory}")
    if cells["DSP48E1"] != (1 if directory.name == "MiserMul" else 0):
        raise SystemExit(f"Unexpected {label} DSP count in {directory}")
    return dict(luts=luts, ff=sum(v for k, v in cells.items() if k.startswith("FD")),
                carry4=cells["CARRY4"], srl=cells["SRL16E"], bram18=cells["RAMB18E1"],
                dsp=cells["DSP48E1"])


def routed(directory, seed, pins, system):
    path = directory / f"routed-{seed}.json"
    top = json.loads(path.read_text())["modules"]["top"]
    settings = top["settings"]
    if int(settings["route"], 2) != 1 or float(settings["target_freq"]) != CLOCK * 1e6:
        raise SystemExit(f"Missing route or incorrect clock in {path}")
    cells = top["cells"]
    types = Counter(cell["type"] for cell in cells.values())
    pads = {name: c["attributes"]["PACKAGE_PIN"] for name, c in cells.items() if c["type"] == "PAD"}
    if (pads != pins or types["SLICE_FFX"] != system["ff"] or types["CARRY4"] != system["carry4"]
            or types["RAMB18E1_RAMB18E1"] != system["bram18"]
            or types["DSP48E1_DSP48E1"] != system["dsp"]):
        raise SystemExit(f"Unexpected pins or resource counts in {path}")
    # Check instruction RAM, data RAM and the two RV widths' register storage.
    ram = {n: c["parameters"] for n, c in cells.items() if c["type"].startswith("RAMB")}
    required = (["cmem", "dmem"] if not bench.CORES[directory.name]
                else ["rv.code[0]", "rv.code[1]", "rv.data", "rf_ram.memory"])
    if len(ram) != len(required) or any(sum(k in n for n in ram) != 1 for k in required):
        raise SystemExit(f"Unexpected RAM layout in {path}")
    for name, params in ram.items():
        for port in "AB":
            mode = params["WRITE_MODE_" + port]
            if ("dmem" in name and mode != "WRITE_FIRST") or ("rf_ram" in name and mode != "READ_FIRST"):
                raise SystemExit(f"Unexpected RAM mode for {name} in {path}")

    # A5LUT and A6LUT occupy one physical position. Include LUTs used as SRLs.
    positions, slices = set(), set()
    carry_lut1 = 0
    for cell in cells.values():
        attrs = cell["attributes"]
        bel = attrs["NEXTPNR_BEL"]
        if bel.startswith("SLICE_"):
            slices.add(bel.split("/")[0])
        if cell["type"] == "SLICE_LUTX":
            match = re.fullmatch(r"(SLICE_X\d+Y\d+/[ABCD])[56]LUT", bel)
            if not match:
                raise SystemExit(f"Unknown LUT position {bel} in {path}")
            positions.add(match[1])
            if attrs["X_ORIG_TYPE"] == "LUT1" and "CARRY4" in attrs.get("CONSTR_PARENT", ""):
                carry_lut1 += 1

    # The earlier line in this log is the placer's estimate. Only consume the
    # clock report after router2 finishes. This build omits BRAM and DSP timing arcs.
    log = (directory / f"route-{seed}.log").read_text()
    post = log.partition("Routing complete.")[2]
    clocks = re.findall(r"Max frequency for clock '.*?': ([\d.]+) MHz \((PASS|FAIL) at ([\d.]+) MHz\)", post)
    if len(clocks) != 1 or float(clocks[0][2]) != CLOCK or "ERROR:" in log:
        raise SystemExit(f"Missing or invalid post-route timing for {path}")
    mhz, status, _ = clocks[0]
    return dict(seed=seed, packed_lut_cells=types["SLICE_LUTX"], carry_lut1=carry_lut1,
                lut_positions=len(positions), slices=len(slices), logic_mhz=float(mhz), met=status == "PASS")


def report():
    pins = {port: pin for pin, port in re.findall(r"PACKAGE_PIN (\w+).*?get_ports \{([^}]+)\}", XDC.read_text())}
    if len(pins) != 60 or len(set(pins.values())) != 60 or pins["clk"] != "L17":
        raise SystemExit("Expected 60 unique Cmod A7 pins with clk on L17")
    versions = {key: (OUT / f"{key}.txt").read_text().strip() for key in [*TOOLS, "nextpnr"]}
    data = dict(device=PART, target_mhz=CLOCK, versions=versions, serv=SERV_REV, systems={})
    lines = ["# Cmod A7-35T comparison", "", f"`{PART}` · {CLOCK} MHz · seeds 1–10 · SERV `{SERV_REV}`",
             "", "Both Yosys builds ran locally. Only nextpnr-xilinx ran in Docker.",
             "", "Core columns exclude RAM. System columns include the loader, 1 KiB of instructions, "
             "1 KiB of data and any register RAM. Each system uses the same 60 pins.",
             "", "| Yosys | CPU | Core LUTs | Core FF | System LUTs | System FF | CARRY4 | BRAM18 | DSP48E1 | "
             "LUT positions | Slices | Logic MHz | Pass |",
             "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for tool, (_, version) in TOOLS.items():
        data["systems"][tool] = {}
        for name in bench.CORES:
            directory = OUT / tool / name
            core, system = (mapped(directory, label) for label in ("core", "system"))
            rows = [routed(directory, seed, pins, system) for seed in SEEDS]
            data["systems"][tool][name] = dict(core=core, system=system, routes=rows)
            ranges = []
            for key in ("lut_positions", "slices", "logic_mhz"):
                values = [row[key] for row in rows]
                ranges.append(f"{median(values):g} ({min(values):g}–{max(values):g})")
            lines.append(f"| {version} | {bench.label(name)} | {core['luts']} | {core['ff']} | {system['luts']} | "
                         f"{system['ff']} | {system['carry4']} | {system['bram18']} | {system['dsp']} | " +
                         " | ".join(ranges) + f" | {sum(r['met'] for r in rows)}/{len(rows)} |")
    lines += ["", "Yosys LUTs sum LUT1 through LUT6. FF counts exclude registers inside the DSP. "
              "Routed columns show median (min–max). "
              "Count each [physical LUT](https://docs.amd.com/r/en-US/ug474_7Series_CLB/Look-Up-Table) "
              "once even when the 5- and 6-input outputs share it. Slices count all occupied slice sites.",
              "", "**Timing limitation.** The [router timing model]"
              "(https://github.com/openXC7/nextpnr-xilinx/blob/f681eb3a/xilinx/arch.cc#L1175-L1225) "
              "omits block RAM and DSP paths. Logic MHz covers only modeled paths. External I/O timing and "
              "hardware operation are unverified.", "", "## Tools", ""]
    lines += [f"- {key} · `{value}`" for key, value in versions.items()]
    summary = "\n".join(lines) + "\n"
    (OUT / "results.json").write_text(json.dumps(data, indent=2) + "\n")
    (OUT / "summary.md").write_text(summary)
    print(summary)
    if any(not route["met"] for group in data["systems"].values()
           for cpu in group.values() for route in cpu["routes"]):
        raise SystemExit("A modeled path missed the clock constraint")


if __name__ == "__main__":
    os.chdir(bench.ROOT)
    os.environ["LC_ALL"] = "C"
    OUT.mkdir(parents=True, exist_ok=True)
    for filename in ("results.json", "summary.md"):
        (OUT / filename).unlink(missing_ok=True)
    synth()
    route()
    report()
