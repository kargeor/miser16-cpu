#!/usr/bin/env python3
"""Exercise the public C-to-RTL commands, including programs outside the tree."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUN = [sys.executable, ROOT / "tools/run_c.py"]
SWAP = ROOT / "fpga/machxo2/swapcase.c"


class RunC(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="miser test ")
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)

    def invoke(self, *args, data=b"", success=True):
        result = subprocess.run(args, cwd=self.work, input=data, capture_output=True, timeout=120)
        self.assertEqual(result.returncode == 0, success, result.stderr.decode(errors="replace"))
        return result

    def test_make(self):
        result = self.invoke("make", "-s", "-C", ROOT, "run")
        self.assertEqual(result.stdout, b"Hello from C\n")
        self.assertIn(b"LED = 0x00aa", result.stderr)
        self.assertIn(b"T = 0\n", result.stderr)
        source = self.work / "my program.c"
        source.write_text("int main(void) { return -17; }\n")
        result = self.invoke("make", "-s", "-C", ROOT, "run", f"C={source}")
        self.assertEqual(result.stdout, b"")
        self.assertIn(b"T = -17\n", result.stderr)

    def test_two_sources(self):
        (self.work / "inc").mkdir()
        (self.work / "inc/scale.h").write_text("int scale(int value);\n")
        (self.work / "scale.c").write_text("int scale(int value) { return value * FACTOR; }\n")
        (self.work / "main.c").write_text(
            '#include <scale.h>\n#include "uart.h"\n'
            'volatile int input = 7;\n'
            'int main(void) { LED = scale(input); uart_send(0xff); return LED_VALUE; }\n')
        result = self.invoke(*RUN, "main.c", "-O2", "scale.c", "-Iinc", "-DFACTOR=6", "-DLED_VALUE=3",
                             "--mul", "--no-carry", "--spw", "4", "--rpw", "6", "--trace-led")
        self.assertEqual(result.stdout, b"\xff")
        self.assertRegex(result.stderr, rb"cycle \d+ LED = 0x002a")
        self.assertIn(b"T = 3\n", result.stderr)

    def test_serial(self):
        payload = bytes(range(256))
        result = self.invoke(*RUN, SWAP, "--input-file", "-", "--div", "4", data=payload)
        self.assertEqual(result.stdout, payload.swapcase())
        self.assertIn(b"UART input exhausted", result.stderr)
        self.assertNotIn(b"halted", result.stderr)
        result = self.invoke(*RUN, "--input", "Miser 16!", SWAP)
        self.assertEqual(result.stdout, b"mISER 16!")

    def test_missing_input(self):
        (self.work / "prompt.c").write_text(
            '#include "uart.h"\n'
            "int main(void) { uart_send('>'); return *(volatile unsigned *)0xc003; }\n")
        result = self.invoke(*RUN, "prompt.c", success=False)
        self.assertEqual(result.stdout, b">")
        self.assertIn(b"--input", result.stderr)

    def test_cycle_limit(self):
        (self.work / "spin.c").write_text("volatile int flag; int main(void) { for (;;) flag ^= 1; }\n")
        result = self.invoke(*RUN, "spin.c", "--limit", "50", success=False)
        self.assertIn(b"Cycle limit reached after 50 cycles", result.stderr)


if __name__ == "__main__":
    unittest.main()
