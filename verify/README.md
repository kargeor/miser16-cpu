# Verifying Miser 16 CPU

Run these commands from the repository root. The CPU remains a single Verilog file.
The tools below are only needed for simulation and verification.

| Command | What it checks | Tools in addition to Python 3.9+ |
|---|---|---|
| `python3 verify/test_asm.py` | Assembler rules and literal encodings | None |
| `python3 verify/run.py` | Assembler checks and seven RTL runs | Icarus Verilog (`iverilog` and `vvp`) |
| `python3 verify/fuzz.py 5 3000 1` | Random programs across 67 configurations | Yosys with CXXRTL headers and a C++14 compiler |
| `python3 verify/formal.py` | Two bounded proofs from reset | Yosys with the built-in SAT solver |
| `python3 verify/run.py --all` | Assembler, RTL, random and formal checks | Icarus Verilog, Yosys with CXXRTL headers and a C++14 compiler |
| `make -C examples/uart test` | C greeting on the UART and LED pins in three configurations | [Compiler build tools](../compiler/README.md#build-and-run), Icarus Verilog and `awk` |
| `make test-board` | [Three-pin MachXO2](../fpga/machxo2/README.md) startup, UART case swap for all 256 bytes and LED toggles | Compiler build tools and Icarus Verilog |
| `python3 verify/test_bitstream.py` | Custom C firmware, RAM initialization, tiny programs and failed rebuilds | Compiler build tools and [MachXO2 tools](../fpga/machxo2/README.md#build-and-check-the-image) |
| `python3 verify/test_run_c.py` | [C runner](../README.md#run-c-in-rtl), multiple source files, UART I/O, LED trace and timeout | Compiler build tools and Icarus Verilog |
| `sh compiler/test/c/run.sh --rtl` | Return values and UART bytes for all 56 compiler cases on the Verilog CPU | Compiler build tools and Icarus Verilog |

The scripts exit with a nonzero status on failure. Generated files go under `build/`.
For Yosys, the scripts try `yowasp-yosys` first and then `yosys`. Set `YOSYS` or `CXX`
to select a particular executable. Use `JOBS=2` to limit parallel builds and proofs.

## GitHub Actions

The [Tests workflow](../.github/workflows/tests.yml) runs on pushes, pull requests
and manual dispatches. To reproduce its three jobs locally, install the
[MachXO2 tools](../README.md#machxo2-synthesis) and run the following commands
from a clean checkout.

```sh
JOBS=2 python3 verify/run.py --all
make -C compiler -j2 test
make -C examples/uart test
make test-board
python3 verify/test_run_c.py
sh compiler/test/c/run.sh --rtl
make synth YOSYS=yowasp-yosys NEXTPNR=yowasp-nextpnr-machxo2
YOSYS=yowasp-yosys NEXTPNR=yowasp-nextpnr-machxo2 python3 verify/test_bitstream.py
make bitstream YOSYS=yowasp-yosys NEXTPNR=yowasp-nextpnr-machxo2
```

The CPU job also checks for known local-only paths in Git, including private notes,
downloaded sources and build outputs. Review the origin of new files separately.
The compiler job fetches and verifies the [widcc front end](../compiler/README.md#where-the-c-front-end-comes-from)
and runs 56 tests in the compiler simulator. It then runs [Hello World](../examples/uart/README.md)
on the example SoC with hardware wait states, software polling and the program loader.
It also tests the C runner and repeats the 56 compiler cases on the Verilog SoC.

The synthesis job builds the default firmware and checks the routed SoC at 25 MHz.
The [report script](../fpga/machxo2/synth.py) checks block RAM inference and
write-first behavior on both ports. It uses the final clocked path from nextpnr,
excluding asynchronous I/O paths. The [firmware test](test_bitstream.py) checks
that changing only a C initializer changes the bitstream while the instructions
stay identical. The job also routes the three-pin board design,
unpacks the SRAM image, checks oscillator and RAM settings and verifies that
repacking gives the same bytes. Only the timing example's reports and logs are uploaded.

## Follow one program

```sh
python3 tools/runsim.py examples/asm/b_sum.miser16 --vcd
```

Open `build/runsim/b_sum.vcd` in a waveform viewer. In `tb`, watch `current_pc`
and `i_data` for the executing instruction. The CPU already presents the next
instruction address on `i_addr`. When `m_we` is high with `m_addr` equal to 64,
`m_wdata` should be 78. The final jump at PC 15 ends the run on cycle 60.
The first three clocks hold reset and do not count toward that total.

The [runner](../tools/runsim.py) assembles the program, loads the same code and
data into the [Verilog testbench](../tools/tb.v) and the [independent ISA model](spec_model.py),
then checks the trace clock by clock. It compares both PCs, `T` and both RAM write
ports, including stack writes. Only bits defined by [ISA 1.0](../docs/ISA.md) count.
For example, only the low `PW` bits of a saved return address are defined.
The summary shows up to eight recent program stores, excluding stack traffic.

End a RAM-only program with `halt: jmp halt`. The checker fails if execution leaves
the program, accesses reserved memory, requests I/O or reaches the cycle limit
without that jump. The default is 100,000 cycles. Use `--limit N` to change it. For I/O and
wait states, use the random tests and formal checks below.

| Program | What to look for |
|---|---|
| [Sum](../examples/asm/b_sum.miser16) | Post-incrementing loads and a loop with a taken branch |
| [Copy](../examples/asm/b_memcpy.miser16) | Twelve words copied from `0x100` to `0x180` |
| [Shift and add](../examples/asm/b_mul.miser16) | 100 × 63 with `--no-a --no-carry` and no multiplier |
| [Self-test](../examples/asm/test.miser16) | Arithmetic, carry, comparisons, nested calls and returns, with and without `--mul` |
| [Multiply](../examples/asm/mul.miser16) | Low and high halves of edge-case products with `--mul` |
| [32-bit product](../examples/asm/m32.miser16) | Both halves of `0xffff × 300` with `--mul` |

The [assembler tests](test_asm.py) also exercise 26 acceptance and rejection cases,
execute the expansions of all 65,536 constants in the ISA model and compare the two
legality checks for every branch and ALU encoding across eight feature combinations.

## Random programs and replay

```sh
python3 verify/fuzz.py 5 3000 1
```

The arguments set the number of programs per configuration, clocks per program
and first seed. The [generator](fuzz.py) covers all 64 combinations of `HAS_A`,
`HAS_CARRY`, `IO_WRITE`, `IO_READ`, `IO_WAIT` and `MUL`, plus three configurations
with different stack or memory sizes. An optional fourth argument filters configuration
names. For example, `python3 verify/fuzz.py 5 3000 1 MUL1_PW10` runs one configuration.

Yosys generates a C++ model of the Verilog for each configuration. The [harness](harness.cc)
drives the same resets, memory contents and I/O responses as the Python model.
Each cycle compares PC, stack pointers, defined register bits, RAM writes and
completed I/O transfers. If an undefined value affects control flow or an address,
the reference model ends that program early. The JSON report under `build/fuzz/`
lists the stop reasons, actual cycles compared, and instruction coverage.

For a failure, pass the first seed, failing seed and cycle to [the replay tool](dbg.py).
For example, this command shows the clocks leading up to a simultaneous I/O read and write.

```sh
python3 verify/dbg.py 500001 1800060 88
```

Use the same Python version and pass `--cycles N` if the original run used a length
other than 3,000 clocks. The replay includes the configuration and both traces.

## Bounded formal checks

```sh
python3 verify/formal.py
python3 verify/formal.py io 12
```

The first command checks eight clocks from reset with I/O disabled and again with
reads, writes and wait states enabled. The second checks only the I/O case to depth 12.
The [formal harness](formal.v) supplies a free instruction each cycle, subject to
encoding, hazard and operand assumptions. It restricts ordinary data accesses to
words 4 through 11 and checks the next PC, memory interfaces, reset and I/O behavior.

The solver uses a reduced CPU with four-bit addresses, four entries per stack and
no multiplier. A pass covers the selected depth and assumptions. It cannot establish
unbounded correctness, FPGA memory behavior or timing. The simulation tests exercise
the multiplier and larger memories.

Yosys writes logs to `build/formal/`. If the eight-clock I/O proof fails, run
`python3 verify/ftab.py build/formal/io_8.log` to see the counterexample by cycle.
