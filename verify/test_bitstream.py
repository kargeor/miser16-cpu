#!/usr/bin/env python3
"""Build an external C file and check that its code and data reach the MachXO2 image."""

from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/bitstream"


class Bitstream(unittest.TestCase):
    def test_custom_firmware(self):
        with tempfile.TemporaryDirectory() as directory:
            # A unique stem avoids replacing any existing program in build/bitstream.
            source = Path(directory) / (Path(directory).name + " demo.c")
            image = OUT / (source.stem + ".bit")
            command = ["make", "-s", "bitstream", f"C={source}"]

            def build(text, *options, success=True):
                source.write_text(text)
                result = subprocess.run([*command, *options], cwd=ROOT, text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                self.assertEqual(result.returncode == 0, success, result.stdout)
                self.assertEqual(image.is_file(), success, result.stdout)
                return result.stdout

            # Hold the instructions fixed. Changing only initialized data must
            # change the packed image, even with the same filename and options.
            program = (
                '#include "uart.h"\n'
                'volatile unsigned value = 0xABCD;\n'
                'int main(void) { LED = value; uart_send(value); return 0; }\n'
            )
            build(program, "PW=10", "AW=10")
            first = image.read_bytes()
            code = (OUT / "prog.hex").read_bytes()
            self.assertEqual(len(code.splitlines()), 1024)
            data = (OUT / "prog.data.hex").read_text().lower().splitlines()
            self.assertEqual(len(data), 1024)
            self.assertIn("abcd", data)
            build(program.replace("ABCD", "1234"), "PW=10", "AW=10")
            self.assertEqual((OUT / "prog.hex").read_bytes(), code)
            self.assertNotEqual(image.read_bytes(), first)

            # A tiny program can synthesize without a dedicated instruction RAM.
            build("int main(void) { return 0; }\n")
            self.assertEqual(len((OUT / "prog.hex").read_text().splitlines()), 512)
            build("int main(\n", success=False)
            self.assertFalse((OUT / "summary.md").exists())


if __name__ == "__main__":
    unittest.main()
