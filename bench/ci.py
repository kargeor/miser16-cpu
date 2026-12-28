"""Run the hosted benchmark suite and report changes relative to SERV."""

from concurrent.futures import ThreadPoolExecutor
from functools import partial
import json
import os
import subprocess
import sys

import artix7
import machxo2

OUT = machxo2.OUT / "ci"
MAPPINGS = ("area", "stock", "abc", "short")
CPUS = ("SERV", "Miser", "MiserMul", "QERV", "SERV_C", "QERV_C")

# Hardware and cycle limits use 1626380. Size limits cover the optimized
# compiler at -O2 and count each program before memory padding.
# A change in SERV's results must never conceal a regression in Miser.
LIMITS = {
    "MachXO2 core LUT4s": 184,
    "MachXO2 system LUT4s": 183,
    "MachXO2 packed sites": 217,
    "Artix-7 core LUTs": 144,
    "Artix-7 system LUTs": 146,
    "CRC16 cycles": 29559,
    "CRC32 cycles": 90850,
    "SUM32 cycles": 3335,
    "CRC16 code bytes": 102,
    "CRC32 code bytes": 192,
    "SUM32 code bytes": 148,
}


def run_machxo2():
    reports = {}
    for mode in MAPPINGS:
        command = [sys.executable, "bench/machxo2.py", "--mapping", mode]
        folder = machxo2.OUT
        if mode != "area":
            # Mapping only affects hardware. The simulated RTL is identical.
            command.append("--area-only")
            folder /= mode
        subprocess.run(command, check=True)
        data = json.loads((folder / "results.json").read_text())
        if data["mapping"] != mode or data["serv"] != artix7.SERV_REV:
            sys.exit(f"Unexpected mapping or SERV version in {folder}")
        reports[mode] = data
    return reports


def run_artix7():
    # The MachXO2 tests have already verified the pinned checkout. Keep
    # these synthesis outputs separate from the offline Docker routes.
    root = OUT / "synthesis"
    jobs = [("yowasp", cpu, system) for cpu in CPUS for system in (False, True)]
    with ThreadPoolExecutor(min(3, machxo2.hdl.JOBS)) as pool:
        list(pool.map(partial(artix7.synthesize, root=root), jobs))
    records = {}
    for cpu in CPUS:
        folder = root / "yowasp" / cpu
        records[cpu] = {label: artix7.mapped(folder, label) for label in ("core", "system")}
        if records[cpu]["system"]["bram18"] != (4 if machxo2.CORES[cpu] else 2):
            sys.exit(f"Unexpected Artix-7 block RAM count for {cpu}")
    return records


def measurements(report):
    """Return the same metrics used in the tables and the regression check."""
    area = report["machxo2"]["area"]
    values = {}
    for cpu in CPUS:
        xo = area["systems"][cpu]
        xc = report["artix7"][cpu]
        values[cpu] = {
            "MachXO2 core LUT4s": xo["core"]["LUT4"],
            "MachXO2 system LUT4s": xo["mapped"]["LUT4"],
            "MachXO2 packed sites": xo["sites"],
            "MachXO2 flip-flops": xo["ff"],
            "MachXO2 block RAMs": xo["ebr"],
            "Median Fmax (MHz)": xo["median"],
            "Artix-7 core LUTs": xc["core"]["luts"],
            "Artix-7 system LUTs": xc["system"]["luts"],
            "Artix-7 flip-flops": xc["system"]["ff"],
            "Artix-7 RAMB18": xc["system"]["bram18"],
            "Artix-7 DSP48E1": xc["system"]["dsp"],
        }
        for name in ("CRC16", "CRC32", "SUM32"):
            values[cpu][name + " cycles"] = area["workloads"][name]["cycles"][cpu]
        size_key = machxo2.size_key(cpu)
        for name, workload in area["workloads"].items():
            values[cpu][name + " code bytes"] = workload[size_key]
    return values


def change(value, reference, higher=False):
    delta = (value - reference) / reference
    if not delta:
        return "0.0%"
    return f"{delta if higher else -delta:+.1%}"


def comparison(values, higher=False):
    """Format each value with its change vs SERV unless the baseline is zero."""
    ref = values["SERV"]
    fmt = ".2f" if higher else ",d"
    cells = [f"{ref:{fmt}}"]
    for cpu in CPUS[1:]:
        value = values[cpu]
        delta = f" ({change(value, ref, higher)})" if ref else ""
        cells.append(f"{value:{fmt}}{delta}")
    return " | ".join(cells)


def summary(report):
    area = report["machxo2"]["area"]
    values = measurements(report)
    failures = [f"{key} grew to {values['Miser'][key]:,} (limit {limit:,})"
                for key, limit in LIMITS.items() if values["Miser"][key] > limit]
    lines = [
        "## Miser 16 CPU vs SERV and QERV", "",
        f"Revision `{report['revision']}` · {area['yosys']} · SERV `{area['serv']}`", "",
        "Positive percentages mean fewer resources, cycles or code bytes, or higher Fmax than SERV.",
        "Percentages are omitted when SERV uses zero blocks.", "",
        "| Metric | SERV (ref.) | Miser | Miser + MUL | QERV | SERV + C | QERV + C |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ]
    for metric in values["SERV"]:
        row = {cpu: values[cpu][metric] for cpu in CPUS}
        lines.append(f"| {metric} | {comparison(row, higher=metric == 'Median Fmax (MHz)')} |")
    lines += [
        "", f"MachXO2 uses the area mapping on `{area['device']}`. Fmax covers internal paths only.",
        f"Artix-7 uses synthesis counts for `{artix7.PART}`. Placement and routing use the separate local Docker setup.",
        "", f"RTL simulation at -O2 · {area['cc']} · {area['rvcc']}",
        "Code sizes exclude loader padding. SERV and QERV share one image per ISA (RV32I or RV32IC).", "",
        "### MachXO2 packed sites across mappings", "",
        "| Mapping | SERV (ref.) | Miser | Miser + MUL | QERV | SERV + C | QERV + C | Met 25 MHz |",
        "|---|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for mode, data in report["machxo2"].items():
        systems = data["systems"]
        sites = {cpu: systems[cpu]["sites"] for cpu in CPUS}
        passed = sum(systems[cpu]["met"] for cpu in CPUS)
        total = len(data["seeds"]) * len(CPUS)
        lines.append(f"| {mode} | {comparison(sites)} | {passed}/{total} |")
    lines += ["", "### Miser regression checks", ""]
    lines.extend([f"- {error}" for error in failures] or [f"All {len(LIMITS)} limits passed."])
    return "\n".join(lines) + "\n", failures


def main():
    os.chdir(machxo2.ROOT)
    os.environ.update(LC_ALL="C", YOSYS="yowasp-yosys", NEXTPNR="yowasp-nextpnr-machxo2")
    OUT.mkdir(parents=True, exist_ok=True)
    for name in ("summary.md", "results.json"):
        (OUT / name).unlink(missing_ok=True)
    report = {"revision": machxo2.run(["git", "rev-parse", "HEAD"]),
              "machxo2": run_machxo2(), "artix7": run_artix7()}
    markdown, failures = summary(report)
    report.update(limits=LIMITS, regressions=failures)
    (OUT / "results.json").write_text(json.dumps(report, indent=2, allow_nan=False) + "\n")
    (OUT / "summary.md").write_text(markdown)
    print(markdown)
    if failures:
        sys.exit("Miser exceeded the benchmark limits")


if __name__ == "__main__":
    main()
