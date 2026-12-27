"""Build matching instruction and data RAM images for the UART SoC."""

import argparse
from contextlib import contextmanager
import fcntl
import os
from pathlib import Path
import subprocess
import sys

COMPILER = Path(__file__).resolve().parents[1] / "compiler"


@contextmanager
def build_lock(directory):
    """Serialize writers to shared build files, including separate Make invocations."""
    directory.mkdir(parents=True, exist_ok=True)
    with (directory / ".lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def build_firmware(sources, work, pw=9, aw=9, flags=()):
    """Compile for the blocking UART. Return the instruction count before padding."""
    work.mkdir(parents=True, exist_ok=True)
    # This independent Make process has no access to the parent jobserver.
    # Keep exported compiler and archive settings.
    env = os.environ.copy()
    env.pop("MAKEFLAGS", None)
    env.pop("MFLAGS", None)
    with build_lock(COMPILER / "build"):
        subprocess.run(["make", "-s", "-C", COMPILER, "miser16cc"], check=True, stdout=sys.stderr, env=env)
    command = [
        COMPILER / "miser16cc", "--pw", str(pw), "--aw", str(aw), "-DUART_WAITS",
        *flags, "-I", COMPILER / "examples", *(source.absolute() for source in sources),
        "-o", work / "prog",
    ]
    subprocess.run(command, check=True, stdout=sys.stderr)
    # The compiler emits full data RAM but only the occupied instruction words.
    code = work / "prog.hex"
    words = len(code.read_text().splitlines())
    if not 0 < words <= 1 << pw:
        sys.exit("Invalid instruction image size")
    if len((work / "prog.data.hex").read_text().splitlines()) != 1 << aw:
        sys.exit("Invalid data image size")
    with code.open("a") as image:
        image.write("0000\n" * ((1 << pw) - words))
    return words


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    try:
        build_firmware([args.source], args.directory)
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
