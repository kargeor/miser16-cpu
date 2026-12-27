"""Locate Yosys and CXXRTL headers and compile the random test harness.

Environment variables (all optional):
  YOSYS     the Yosys command. Default: yowasp-yosys if installed, else yosys.
  NEXTPNR   the nextpnr-ecp5 command. Default: yowasp-nextpnr-ecp5, else nextpnr-ecp5.
  CXX       the C++ compiler. Default: c++, then g++, then clang++.
  JOBS      how many programs to run at once. Default: the number of CPUs, at most 8.

Two rules keep this portable:
- Yosys always runs from the repo's top folder with relative file names. YoWASP Yosys puts its own private
  folder at /tmp, so it cannot open an absolute /tmp/... path. Relative names work even in a clone under /tmp.
- Everything generated goes to build/, which git ignores.
"""

import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
try:
    JOBS = int(os.environ.get("JOBS", min(os.cpu_count() or 1, 8)))
    if JOBS < 1:
        raise ValueError
except ValueError:
    sys.exit("JOBS must be a positive integer.")


def rel(path):
    """A path as Yosys should see it: relative to the repo, with forward slashes."""
    return os.path.relpath(os.path.abspath(path), ROOT).replace(os.sep, "/")


def build_dir(*parts):
    d = os.path.join(BUILD, *parts)
    os.makedirs(d, exist_ok=True)
    return d


def _find(var, names):
    names = [os.environ[var]] if os.environ.get(var) else names
    for n in names:
        p = shutil.which(n)
        if p:
            return p
    return None


def yosys_path():
    return _find("YOSYS", ["yowasp-yosys", "yosys"])


def nextpnr_path():
    return _find("NEXTPNR", ["yowasp-nextpnr-ecp5", "nextpnr-ecp5"])


def cxx_path():
    return _find("CXX", ["c++", "g++", "clang++"])


def run(cmd, **kw):
    kw.setdefault("cwd", ROOT)
    return subprocess.run(
        cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True, **kw
    )


def yosys(script, check=True):
    """Run a Yosys script (a string of commands) from the repo's top folder. Returns the finished process."""
    y = yosys_path()
    if not y:
        sys.exit("Yosys not found. Install Yosys or set YOSYS. See verify/README.md.")
    r = run([y, "-q", "-p", script])
    if check and r.returncode:
        sys.exit("Yosys failed:\n" + (r.stdout + r.stderr)[-3000:])
    return r


def cxxrtl_include():
    """The folder that holds cxxrtl/cxxrtl.h, for whichever Yosys is in use."""
    y = yosys_path() or ""
    bases = []
    if "yowasp" in os.path.basename(y):
        # ask the Python that owns the command, so a virtual environment or pipx install also works
        code = "import yowasp_yosys,os;print(os.path.dirname(yowasp_yosys.__file__))"
        pys = [sys.executable, os.path.join(os.path.dirname(os.path.realpath(y)), "python3"), "python3"]
        try:
            with open(y, "rb") as f:
                first = f.readline().decode("utf-8", "replace")
            if first.startswith("#!"):
                pys.insert(0, first[2:].strip().split()[0])
        except OSError:
            pass
        for py in pys:
            try:
                r = run([py, "-c", code])
            except OSError:
                continue
            if r.returncode == 0:
                bases.append(os.path.join(r.stdout.strip(), "share"))
                break
    else:
        cfg = os.path.join(os.path.dirname(y), "yosys-config")
        if os.path.exists(cfg):
            bases.append(run([cfg, "--datdir"]).stdout.strip())
        bases.append(os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(y))), "share", "yosys"))
    for b in bases:
        for sub in ("include/backends/cxxrtl/runtime", "include/backends/cxxrtl"):
            d = os.path.join(b, sub)
            if os.path.exists(os.path.join(d, "cxxrtl", "cxxrtl.h")) or os.path.exists(
                os.path.join(d, "cxxrtl.h")
            ):
                return d
    sys.exit("Found Yosys but not its CXXRTL headers (cxxrtl.h). Looked in: " + ", ".join(bases))


def compile_cxx(sources, exe, includes=(), std="c++14", opt="-O1"):
    c = cxx_path()
    if not c:
        sys.exit("No C++ compiler found. Install a C++14 compiler or set CXX.")
    r = run(
        [c, opt, "-std=" + std] + [x for i in includes for x in ("-I", i)] + ["-o", exe] + list(sources)
    )
    if r.returncode:
        sys.exit("C++ compile failed:\n" + r.stderr[-3000:])
    return exe
