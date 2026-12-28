#!/usr/bin/env python3
"""Build and measure six reloadable systems on the MachXO2-1200."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import math
import os
from pathlib import Path
from statistics import median
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import hdl

DEVICE = "LCMXO2-1200HC-6TG100C"
CLOCK = 25
SEEDS = range(1, 11)
CORES = {"Miser": 0, "MiserMul": 0, "SERV": 1, "QERV": 4, "SERV_C": 1, "QERV_C": 4}
OUT = Path("build/compare")
YOSYS = os.getenv("YOSYS", "yosys")
PNR = os.getenv("NEXTPNR", os.getenv("NEXTPNR_MACHXO2", "nextpnr-machxo2"))
MISER = ["miser16cpu.v", "rtl/miser16cpu_soc.v"]
# Both widths share a pinned checkout. The two RV32IC configurations
# additionally need the compressed decoder and halfword fetch aligner.
SERV_REV = "f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8"
MODULES = "alu bufreg bufreg2 ctrl decode immdec mem_if rf_if rf_ram rf_ram_if rf_top state top"
SERV = [f"build/serv/rtl/serv_{name}.v" for name in MODULES.split()]
COMPRESSED_SOURCES = ["build/serv/rtl/serv_compdec.v", "build/serv/rtl/serv_aligner.v"]
HARNESS = "fpga/machxo2/compare.v"


def label(name):
    return "Miser + MUL" if name == "MiserMul" else name.replace("_C", " + C")


def size_key(name):
    if CORES[name]:
        return "rvc_bytes" if name.endswith("_C") else "rv_bytes"
    return "mul_bytes" if name == "MiserMul" else "miser_bytes"


def sources(name):
    if not CORES[name]:
        return MISER
    return SERV + COMPRESSED_SOURCES if name.endswith("_C") else SERV


def serv_options(name):
    options = f"-set W {CORES[name]} -set WITH_CSR 0 -set MDU 0"
    return options + (" -set COMPRESSED 1 -set ALIGN 1" if name.endswith("_C") else "")


def harness_options(name):
    # Both Miser variants select KIND=0. Enable the product path explicitly.
    options = f"-set KIND {CORES[name]}"
    if name == "MiserMul":
        return options + " -set MUL 1"
    return options + (" -set COMPRESSED 1" if name.endswith("_C") else "")


def run(command, log=None, cwd=ROOT):
    """Capture each tool's diagnostics beside its outputs."""
    result = subprocess.run(command, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if log:
        log.write_text(result.stdout)
    if result.returncode:
        sys.exit(f"{command[0]} failed (log {log})\n{result.stdout[-1500:]}")
    return result.stdout.strip()


def fetch_serv():
    revision = run(["sh", "bench/fetch_serv.sh"]).splitlines()[-1]
    if revision != SERV_REV:
        sys.exit(f"Expected SERV at {SERV_REV}")
    for path in SERV + COMPRESSED_SOURCES:
        license_id = "Apache-2.0" if path.endswith("serv_compdec.v") else "ISC"
        if f"SPDX-License-Identifier: {license_id}" not in (ROOT / path).read_text():
            sys.exit(f"Unexpected license header in {path}")
    return revision


def smoke_test(out=OUT):
    sim = out / "test_compare"
    run(["iverilog", "-g2012", "-s", "test_compare", "-o", sim, *MISER, *SERV, *COMPRESSED_SOURCES,
         HARNESS, "fpga/machxo2/test_compare.v"], out / "iverilog.log")
    print(run(["vvp", sim], out / "test_compare.log"))


def lattice(top, mapping):
    """Use one recipe for every CPU, with or without its memories."""
    synth = f"synth_lattice -family xo2 -top {top}"
    if mapping == "stock":
        return synth + "; "
    synth += " -run :map_gates; "
    if mapping == "short":
        # Implement short additions in LUTs before inferring carry chains.
        synth += "techmap -map +/techmap.v t:$alu r:Y_WIDTH<=8 %i; "
    section = " gates:" if mapping == "abc" else ""
    return synth + f"script fpga/machxo2/area.ys{section}; "


def yosys(script, log):
    # YoWASP can stop forwarding stdout when ABC9 starts. The Yosys log
    # still records the rest of synthesis and the SAT proof.
    result = subprocess.run([YOSYS, "-q", "-l", log, "-p", script])
    if result.returncode:
        sys.exit(f"{YOSYS} failed. See {log}")


def synthesize(name, directory, mapping):
    width = CORES[name]
    mul = name == "MiserMul"
    out = directory / name
    out.mkdir(exist_ok=True)

    # Core-only pass. Leave the RAM outside the core in this count.
    # SERV keeps its serial register interface. Expose the storage module's
    # ports so the entire register bus remains observable at both widths.
    if width:
        core = ("read_verilog -defer " + " ".join(sources(name)) + "; "
                f"chparam {serv_options(name)} serv_rf_top; "
                "hierarchy -check -top serv_rf_top; select -assert-count 1 serv_rf_top/c:rf_ram; "
                "expose -evert serv_rf_top/c:rf_ram; ")
    else:
        core = "read_verilog miser16cpu.v; "
        if mul:
            core += "chparam -set MUL 1 miser16cpu; "
    core += lattice("serv_rf_top" if width else "miser16cpu", mapping)
    core += ("setattr -mod -unset keep_hierarchy; flatten; check -assert; "
             f"tee -o {out}/core.json stat -json")
    if name == "Miser":
        # The formal reference covers the default core's 45 state bits.
        # test_compare.v exercises the separate MUL datapath on all runs.
        core += ("; design -stash netlist; script verify/machxo2.ys reference; "
                 "design -load netlist; script verify/machxo2.ys prove")
    yosys(core, out / "core.log")
    cells = json.loads((out / "core.json").read_text())["design"]["num_cells_by_type"]
    if cells.get("DP8KC") or not cells.get("LUT4"):
        sys.exit(f"Unexpected core-only mapping for {name}: {cells}")
    if not width and mapping in ("area", "short") and cells.get("PFUMX") != 16:
        sys.exit("Expected a dedicated mux in each Miser logic slice")

    # No fixed firmware. The loader keeps every instruction bit programmable.
    files = " ".join(sources(name) + [HARNESS])
    system = (f"read_verilog -defer {files}; chparam {harness_options(name)} compare; "
              "hierarchy -check -top compare; ")
    if width:
        system += 'select -assert-count 1 */m:memory; setattr -set ram_style "block" */m:memory; '
    else:
        # Match the RV loader. Neither system executes code while RAM is
        # being loaded, so the value read during a loader write is unused.
        system += "select -assert-count 1 */m:cmem; setattr -set no_rw_check 1 */m:cmem; "
    system += lattice("compare", mapping)
    system += (f"check -assert; write_json {out}/system.json; "
               f"tee -o {out}/stats.json stat -json -top compare")
    yosys(system, out / "system.log")
    net = json.loads((out / "system.json").read_text())["modules"]["compare"]
    blocks = {n: c["parameters"] for n, c in net["cells"].items() if c["type"] == "DP8KC"}
    layout = {"rv.code": 2, "rv.data": 2, "rf_ram.memory": 1} if width else {"cmem": 1, "dmem": 2}
    for part, count in layout.items():
        if sum(part in n for n in blocks) != count:
            sys.exit(f"Unexpected {name} RAM layout: {list(blocks)}")
    for block, params in blocks.items():
        if "dmem" in block and any(params.get("WRITEMODE_" + p) != "WRITETHROUGH" for p in "AB"):
            sys.exit(f"Missing write-first data port on {block}")
        if "rf_ram" in block and any(params.get("WRITEMODE_" + p) != "READBEFOREWRITE" for p in "AB"):
            sys.exit(f"Unexpected register RAM mode on {block}")
    mapped = json.loads((out / "stats.json").read_text())["design"]["num_cells_by_type"]
    keys = ("LUT4", "PFUMX", "CCU2D", "TRELLIS_FF")
    return {key: cells.get(key, 0) for key in keys}, {key: mapped.get(key, 0) for key in keys}


def route(job, directory):
    name, seed = job
    out = directory / name
    report = out / f"route-{seed}.json"
    run([PNR, "--device", DEVICE, "--json", out / "system.json",
         "--lpf", "fpga/machxo2/hello.lpf", "--lpf-allow-unconstrained",
         "--freq", str(CLOCK), "--seed", str(seed), "--timing-allow-fail",
         "--report", report], out / f"route-{seed}.log")
    data = json.loads(report.read_text())
    (clock,) = data["fmax"].values()
    mhz = clock["achieved"]
    if not math.isclose(clock["constraint"], CLOCK) or not math.isfinite(mhz) or mhz <= 0:
        sys.exit(f"Bad clock report in {report}")
    usage = data["utilization"]
    sites, ff, ram, pins = (usage[key]["used"] for key in ("TRELLIS_COMB", "TRELLIS_FF", "DP8KC", "TRELLIS_IO"))
    if ram != (5 if CORES[name] else 3) or pins != 60:
        sys.exit(f"Unexpected EBR or I/O use in {report}")
    return (sites, ff, ram), mhz


def measure(pool, directory, mapping):
    counts = dict(zip(CORES, pool.map(lambda name: synthesize(name, directory, mapping), CORES)))
    jobs = [(name, seed) for name in CORES for seed in SEEDS]
    routes = dict(zip(jobs, pool.map(lambda job: route(job, directory), jobs)))
    systems = {}
    for name in CORES:
        rows = [routes[name, seed] for seed in SEEDS]
        if len({area for area, _ in rows}) != 1:
            sys.exit(f"Resource use varies by seed on {name}")
        sites, ff, ram = rows[0][0]
        mhz = [freq for _, freq in rows]
        core, mapped = counts[name]
        systems[name] = dict(core=core, mapped=mapped, sites=sites, ff=ff, ebr=ram, fmax=mhz,
                             median=median(mhz), met=sum(f >= CLOCK for f in mhz))
    return systems


def summary(results):
    lines = [
        f"# MachXO2 comparison · {DEVICE} · {results['mapping']} mapping",
        "", f"{results['yosys']} · {results['nextpnr']} · SERV `{results['serv']}`",
        "", f"Routed systems at {CLOCK} MHz, seeds {SEEDS.start}–{SEEDS.stop - 1}. Internal timing only.",
        "", "| System | LUT4 | PFUMX | CCU2D | COMB | FF | EBR | Median MHz | Range MHz | Met |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for name, row in results["systems"].items():
        mhz = row["fmax"]
        mapped = row["mapped"]
        lines.append(f"| {label(name)} | {mapped['LUT4']} | {mapped['PFUMX']} | {mapped['CCU2D']} "
                     f"| {row['sites']} | {row['ff']} | {row['ebr']} | {row['median']:.2f} "
                     f"| {min(mhz):.2f}–{max(mhz):.2f} | {row['met']}/{len(mhz)} |")
    lines += ["", "Yosys counts LUT4, PFUMX and CCU2D before packing. COMB includes carry logic after packing."]
    lines += ["", "| Core only | LUT4 | PFUMX | CCU2D | FF |", "|---|---:|---:|---:|---:|"]
    for name, row in results["systems"].items():
        core = row["core"]
        lines.append(f"| {label(name)} | {core['LUT4']} | {core['PFUMX']} | {core['CCU2D']} | {core['TRELLIS_FF']} |")
    if "workloads" in results:
        lines += ["", f"RTL cycles between output writes · {results['cc']} · {results['rvcc']} · -O2",
                  "", "Each entry shows executable bytes / timed cycles.", "",
                  "| Workload | Result | " + " | ".join(map(label, CORES)) + " |",
                  "|---|---:|" + "---:|" * len(CORES)]
        for name, row in results["workloads"].items():
            cells = [f"{row[size_key(cpu)]} / {row['cycles'][cpu]:,}" for cpu in CORES]
            lines.append(f"| {name} | {row['answer']} | " + " | ".join(cells) + " |")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--area-only", action="store_true", help="skip the C workloads and cross compiler")
    parser.add_argument("--mapping", choices=("stock", "abc", "area", "short"), default="area",
                        help="Yosys mapping recipe for all cores (default area)")
    args = parser.parse_args()
    os.chdir(ROOT)
    os.environ["LC_ALL"] = "C"
    out = OUT if args.mapping == "area" else OUT / args.mapping
    out.mkdir(parents=True, exist_ok=True)
    for file in ("results.json", "summary.md"):
        (out / file).unlink(missing_ok=True)
    revision = fetch_serv()
    results = dict(device=DEVICE, target_mhz=CLOCK, seeds=list(SEEDS), serv=revision, mapping=args.mapping,
                   yosys=run([YOSYS, "-V"]).splitlines()[-1].split(" (")[0],
                   nextpnr=run([PNR, "--version"]).splitlines()[-1])
    smoke_test(out)
    print(f"Routing {len(CORES)} systems across {len(SEEDS)} seeds on {DEVICE}", flush=True)
    with ThreadPoolExecutor(min(4, hdl.JOBS)) as pool:
        results["systems"] = measure(pool, out, args.mapping)
        if not args.area_only:
            from workloads import benchmark
            benchmark(results, pool, run, out, sources, HARNESS, CORES)
    report = summary(results)
    (out / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    (out / "summary.md").write_text(report)
    print(report)
    print(f"Reports and logs in {out}/")
    if any(row["met"] != len(SEEDS) for row in results["systems"].values()):
        sys.exit("One or more routes missed the clock target")


if __name__ == "__main__":
    try:
        main()
    except OSError as error:
        sys.exit(str(error))
