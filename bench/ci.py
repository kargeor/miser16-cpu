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
CPUS = ("SERV", "Miser", "QERV")

# Maximum Miser counts measured at 1626380 with the pinned tools.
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
        if records[cpu]["system"]["bram18"] != (2 if cpu == "Miser" else 4):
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
        }
        for name in ("CRC16", "CRC32", "SUM32"):
            values[cpu][name + " cycles"] = area["workloads"][name]["cycles"][cpu]
    return values


def change(value, reference, higher=False):
    delta = (value - reference) / reference
    if not delta:
        return "0.0%"
    return f"{delta if higher else -delta:+.1%}"


def summary(report):
    area = report["machxo2"]["area"]
    values = measurements(report)
    failures = [f"{key} grew to {values['Miser'][key]:,} (limit {limit:,})"
                for key, limit in LIMITS.items() if values["Miser"][key] > limit]
    lines = [
        "## Miser 16 CPU vs SERV and QERV", "",
        f"Revision `{report['revision']}` · {area['yosys']} · SERV `{area['serv']}`", "",
        "SERV is the reference. Positive percentages mean fewer resources, fewer cycles or higher Fmax.", "",
        "| Metric | SERV | Miser | Miser vs SERV | QERV | QERV vs SERV |",
        "|---|---:|---:|---:|---:|---:|",
    ]
    for metric in values["SERV"]:
        ref, miser, qerv = (values[cpu][metric] for cpu in CPUS)
        higher = metric == "Median Fmax (MHz)"
        fmt = ".2f" if higher else ",d"
        lines.append(f"| {metric} | {ref:{fmt}} | {miser:{fmt}} | **{change(miser, ref, higher)}** "
                     f"| {qerv:{fmt}} | {change(qerv, ref, higher)} |")
    lines += [
        "", f"MachXO2 uses the area mapping on `{area['device']}`. Fmax covers internal paths only.",
        f"Artix-7 uses synthesis counts for `{artix7.PART}`. Placement and routing use the separate local Docker setup.",
        "", f"RTL simulation at -O2 · {area['cc']} · {area['rvcc']}", "",
        "### MachXO2 packed sites across mappings", "",
        "| Mapping | SERV | Miser | Miser vs SERV | QERV | QERV vs SERV | Routes meeting 25 MHz |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ]
    for mode, data in report["machxo2"].items():
        systems = data["systems"]
        ref, miser, qerv = (systems[cpu]["sites"] for cpu in CPUS)
        passed = sum(systems[cpu]["met"] for cpu in CPUS)
        total = len(data["seeds"]) * len(CPUS)
        lines.append(f"| {mode} | {ref} | {miser} | {change(miser, ref)} | {qerv} | {change(qerv, ref)} "
                     f"| {passed}/{total} |")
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
