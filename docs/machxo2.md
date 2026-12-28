# Miser 16 CPU, SERV and QERV on MachXO2

We built six systems for the **LCMXO2-1200HC-6TG100C**. Miser runs with
and without its multiplier. SERV and QERV each run with and without the
RISC-V compressed instruction extension (+ C). All six fit the same three
C workloads in on-chip RAM. Timing comes from place and route. Cycle counts
come from RTL simulation.

## Automated benchmarks

The [Benchmarks workflow](../.github/workflows/benchmarks.yml) runs on
pushes to `main`, pull requests and manual dispatch. Select a run on
[GitHub Actions](https://github.com/kargeor/miser16-cpu/actions/workflows/benchmarks.yml)
to see the SERV-relative tables. Download **cpu-benchmarks** for FPGA
resources, per-seed clocks and small C workloads. **coremark-results**
contains the [six-CPU comparison](#why-the-larger-benchmark-is-separate)
and **coremark-profile-results** covers [profile-guided inlining on Miser](coremark.md#profile-guided-inlining-experiment).
Each artifact contains only `summary.md` and `results.json` and expires
after seven days.

After installing the [prerequisites below](#reproduce-the-comparison), run
`make compare-ci` from the repository root. The runner uses YoWASP for
both targets. GitHub uses the Linux x64 build of
[xPack RISC-V GCC 15.2.0](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/tag/v15.2.0-1)
and checks its SHA-256 against the [package manifest](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/blob/v15.2.0-1.1/package.json).
For local runs, use the same release for your platform to reproduce the
RV32I and RV32IC code sizes and cycle counts. Reports go to `build/compare/ci/`.

The suite checks **240 routes** at 25 MHz across four mappings, six
configurations and ten seeds. All routes must meet timing. Each mapping
also checks the loader, RAM layout and mapped default Miser core. The
three C workloads run once per configuration for **18 simulations**
because the RTL is shared across mappings. The Artix-7 step builds core
and system netlists with the same Yosys settings as the [local comparison](artix7.md).
Only the local flow measures routed LUT positions and slices for Artix-7.

The [11 regression checks](../bench/ci.py) cover the default Miser.
The five hardware limits use results from commit `1626380` for core and
system LUTs on both targets and packed sites on MachXO2 with the `area`
mapping. The other six checks limit both timed cycles and unpadded
`-O2` code bytes to the [Miser results below](#work-done-at-a-common-clock).
SERV is the reference for every percentage in the six-CPU comparison.
The checks use absolute counts so a change to SERV cannot mask a regression.

## Reproduce the comparison

From the repository root on Linux or macOS, install Python 3.9+, Git, GNU Make,
Icarus Verilog and the [MachXO2 tools](../fpga/machxo2/requirements.txt).
For the full run, add the [compiler build tools](../compiler/README.md#build-and-run)
and a bare-metal RISC-V GCC toolchain with RV32I and RV32IC support,
objdump and objcopy.

```sh
# Use the same FPGA tools as the tables below, inside a Python virtual environment.
python3 -m pip install --only-binary=:all: -r fpga/machxo2/requirements.txt
export YOSYS=yowasp-yosys NEXTPNR=yowasp-nextpnr-machxo2
make compare
make compare-area MAPPING=stock
make compare-area MAPPING=abc
make compare-area MAPPING=short
```

Use `make compare-area` for the harness checks, synthesis and routing without
either C compiler. Native tools named `yosys` and `nextpnr-machxo2` also work.
Set `RVCC` to a tool prefix such as `riscv64-unknown-elf-` if needed. The
default search tries `riscv-none-elf-` first. Use `JOBS=2` to limit parallelism.

The [runner](../bench/machxo2.py) writes `build/compare/summary.md` and
`build/compare/results.json`. Each CPU directory contains the core and system
reports, mapped system JSON and ten route logs and reports. The workload
directories contain program images, instruction listings and simulation logs.
The default `area` run uses `build/compare/`. The three other settings have
their own subdirectories, so you can inspect the reports side by side.
To repeat the runs with native tools, set `YOSYS=yosys` and
`NEXTPNR=nextpnr-machxo2`. Save the first set of reports before switching tools.

### One upstream checkout

The [fetch script](../bench/fetch_serv.sh) clones [SERV at f200eb2](https://github.com/olofk/serv/tree/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8)
into `build/serv/` on first use. The [upstream core definition](https://github.com/olofk/serv/blob/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8/serv.core)
defines both widths. SERV processes one bit per cycle and QERV processes four.
The script reuses that checkout offline and refuses a different revision or
local changes to the RTL or license. Move the directory aside to keep local
edits before fetching a fresh copy.

The checkout stays outside Miser's Git history. Miser's [MIT license](../LICENSE)
covers the local comparison code. The 13 shared RTL files carry the
[upstream ISC license](https://github.com/olofk/serv/blob/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8/LICENSE).
SERV + C and QERV + C use two additional files from that checkout.

- Olof Kindgren's [instruction fetch aligner](https://github.com/olofk/serv/blob/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8/rtl/serv_aligner.v)
  carries an ISC notice.
- The [compressed decoder](https://github.com/olofk/serv/blob/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8/rtl/serv_compdec.v)
  credits lowRISC contributors, ETH Zurich, the University of Bologna and
  the SERV adaptation by `@Abdulwadoodd`. It carries an [Apache-2.0 license](https://www.apache.org/licenses/LICENSE-2.0).

## What gets built

The [harness](../fpga/machxo2/compare.v) exposes the same 60 I/O pins in each
build. While reset is asserted, a host loads 512 halfwords of instructions.
A final clock under reset primes the first fetch. Keeping the loader active
in the design prevents synthesis from specializing the CPU for a particular
program. Each system has 1 KiB of instruction RAM, 1 KiB of data RAM and
a write-only 16-bit output port with 15 address bits.

| Property | Miser 16 CPU | SERV and QERV |
|---|---|---|
| Instruction memory | 512 × 16, one block | 256 × 32, two blocks |
| Data memory | 512 × 16, two dual-port blocks | 256 × 32 with byte enables, two blocks |
| Stack and register storage | 32 words per stack inside data RAM, leaving 448 words | One extra RAM block for RISC-V registers |
| Configuration | A and carry enabled, MUL off or on, no I/O reads or waits | CSR and multiply/divide off, compressed instructions off or on, register RAM bus width 2 or 8 |
| Memory access | Synchronous reads and same-port write forwarding | Separate instruction and data buses, one-clock acknowledgments |

Equal RAM capacity gives different instruction counts and usable data space.
The benchmark checks the mapped RAMs, including write-first behavior on both
Miser data ports. Both instruction memories ignore read collisions during
loading. The RV data interface ignores read data during stores. Miser reserves
cross-port stack aliases in [ISA 1.0](ISA.md#12-memory-map-data-addresses).

The RV32IC builds set `COMPRESSED=1` and `ALIGN=1` on `serv_rf_top`.
The decoder expands 16-bit instructions for the existing datapath. When
the PC points to the upper half of a 32-bit word, the aligner fetches
another word to assemble the instruction. The memory size stays fixed.

The [loader test](../fpga/machxo2/test_compare.v) checks a RAM round trip
and one write of 42 at port `0x4004`. The RISC-V programs clear the second
byte of `0x012A` and must preserve the first. The RV32IC programs also
put a 32-bit instruction across a fetch boundary after a 16-bit `c.li`.
Default Miser adds 40 and 2. Miser + MUL multiplies 6 by 7.

The [equivalence check](../verify/machxo2.ys) takes the mapped default Miser core
from each synthesis run and expands its FPGA cells using Yosys's simulation
models. Starting from any matching values of the 45 register bits, the SAT
solver checks every output now and every register and output after one edge.
This covers the default CPU with arbitrary instruction and memory inputs.
The loader test and memory checks cover the system interfaces separately.

## How Yosys settings affect area

The stock Yosys 0.72 flow gave SERV a 43-site lead over Miser. Changing
ABC alone narrowed the gap to 34. Two mapping rules for Miser then saved
another 38 sites, giving Miser a four-site lead. Moving short adders into
LUTs gave SERV the smallest system of all at 208 sites on this toolchain.

Each row uses one recipe across all six systems. Entries show **packed
COMB sites / median MHz** over seeds 1 through 10 at a 25 MHz target.
YoWASP pairs Yosys 0.72 with nextpnr-machxo2 0.11.1. The native build
pairs Yosys 0.63+194 with nextpnr-machxo2 0.10-26-g764c6a66.

| Yosys | `MAPPING` | Miser 16 CPU | Miser + MUL | SERV | SERV + C | QERV | QERV + C |
|---|---|---:|---:|---:|---:|---:|---:|
| 0.72 | `stock` | 277 / 67.96 | 969 / 51.32 | 234 / 86.97 | 446 / 71.83 | 339 / 70.48 | 575 / 61.86 |
| 0.72 | `abc` | 255 / 66.85 | 961 / 51.29 | 221 / 78.59 | 449 / 61.93 | 329 / 64.08 | 556 / 61.26 |
| 0.72 | `area` | 217 / 66.21 | 928 / 50.07 | 221 / 78.59 | 449 / 61.93 | 329 / 64.08 | 556 / 61.26 |
| 0.72 | `short` | 213 / 64.74 | 923 / 51.23 | 208 / 83.24 | 421 / 63.75 | 310 / 64.18 | 523 / 60.07 |
| 0.63+194 | `stock` | 258 / 66.96 | 966 / 52.50 | 228 / 93.59 | 444 / 72.31 | 334 / 70.32 | 552 / 71.37 |
| 0.63+194 | `abc` | 254 / 65.80 | 977 / 52.17 | 220 / 78.54 | 451 / 66.03 | 328 / 66.52 | 550 / 59.19 |
| 0.63+194 | `area` | 220 / 67.25 | 944 / 51.52 | 220 / 78.54 | 441 / 64.36 | 329 / 65.43 | 554 / 59.67 |
| 0.63+194 | `short` | 213 / 67.05 | 945 / 51.40 | 206 / 85.05 | 429 / 60.56 | 310 / 63.24 | 525 / 58.83 |

- **`stock`** runs `synth_lattice -family xo2` with its standard mapper.
- **`abc`** uses [ABC's four-input area mapping](../fpga/machxo2/area.ys)
  with four passes each of area-flow and exact-area recovery.
- **`area`** is the default for the comparison, `make synth` and `make bitstream`.
  It keeps carry inference and adds [two Yosys rules](../fpga/machxo2/area_map.v).
  One puts conditional inversion and carry-out on the adder's carry chain.
  The other uses a dedicated PFUMX to choose between two LUT4s per logic bit.
  Only Miser has the matching modules. SERV and QERV use unmodified upstream RTL.
- **`short`** uses the same rules but first maps arithmetic up to eight bits
  wide into ordinary LUTs. This removes four two-bit carry cells from Miser
  and all six from SERV. It also removes the logic needed to enter and exit
  those chains. On 0.72, SERV's LUT4 count rose from 199 to 206 while its
  packed site count fell from 221 to 208.

Compared with `short`, the default costs Miser four more sites and gains
1.47 MHz in median Fmax on 0.72. The [Artix-7 build](artix7.md) uses a
separate Yosys flow. All settings leave ISA 1.0 and the CPU source unchanged.

## Routed area and timing

With `MAPPING=area` and the pinned YoWASP tools, nextpnr fixes the
[clock](../fpga/machxo2/hello.lpf) to pin 88 and places the other pins
automatically. Fmax covers internal clocked paths, including RAM paths.
External I/O timing and physical board operation remain unverified.

| System | COMB sites | Share of 1,280 | FFs | EBRs | Median Fmax | Min–max MHz | Met 25 MHz |
|---|---:|---:|---:|---:|---:|---:|---:|
| Miser 16 CPU | 217 | 17.0% | 45 | 3 | 66.21 MHz | 63.95–72.63 | 10/10 |
| Miser + MUL | 928 | 72.5% | 79 | 3 | 50.07 MHz | 48.49–53.00 | 10/10 |
| SERV | 221 | 17.3% | 166 | 5 | 78.59 MHz | 70.44–84.01 | 10/10 |
| SERV + C | 449 | 35.1% | 184 | 5 | 61.93 MHz | 58.02–63.82 | 10/10 |
| QERV | 329 | 25.7% | 195 | 5 | 64.08 MHz | 57.62–67.97 | 10/10 |
| QERV + C | 556 | 43.4% | 213 | 5 | 61.26 MHz | 57.69–63.77 | 10/10 |

COMB is nextpnr's packed `TRELLIS_COMB` count including carry logic.
FFs and EBRs are `TRELLIS_FF` and `DP8KC`. Counts include the memory interfaces,
loader and output port. They were constant across all ten seeds.

| Seed | Miser MHz | Miser + MUL MHz | SERV MHz | SERV + C MHz | QERV MHz | QERV + C MHz |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 66.23 | 48.81 | 84.01 | 63.82 | 66.02 | 57.70 |
| 2 | 72.63 | 52.72 | 78.72 | 63.54 | 57.62 | 58.93 |
| 3 | 63.95 | 50.16 | 78.46 | 59.86 | 61.04 | 57.69 |
| 4 | 66.20 | 53.00 | 70.44 | 63.50 | 63.64 | 62.12 |
| 5 | 65.13 | 49.85 | 75.38 | 62.85 | 66.04 | 63.77 |
| 6 | 71.18 | 48.49 | 78.75 | 58.48 | 64.52 | 62.42 |
| 7 | 64.00 | 52.46 | 82.42 | 63.78 | 62.26 | 61.98 |
| 8 | 65.17 | 49.26 | 82.08 | 58.02 | 65.85 | 60.55 |
| 9 | 66.52 | 50.88 | 74.39 | 61.02 | 67.97 | 62.10 |
| 10 | 69.51 | 49.97 | 75.53 | 59.77 | 63.07 | 60.24 |

The slowest clocked paths changed with the hardware options. Each
`route-<seed>.json` records the path endpoints and delays.

- **Miser** had six paths from instruction RAM to data RAM, three in the
  opposite direction and one from instruction RAM to the top-of-stack
  register. With MUL, all ten ran from data RAM to the product register.
- **SERV and QERV** had ten and nine paths respectively ending at the
  register file's write-data register.
- **SERV + C and QERV + C** had ten and nine paths respectively from
  instruction RAM to the immediate decoder.

### CPU logic before packing

A separate synthesis pass removes the loader, output decoding and memories.
The RISC-V builds retain the serial register interface and expose the ports of
`serv_rf_ram`. This excludes both the storage and its register-zero masking
logic. Yosys optimizes each build independently, so the core and system LUT
counts can differ even when the logic around the core is small.

| Design | LUT4 | PFUMX | Two-bit carry cells (CCU2D) | FFs |
|---|---:|---:|---:|---:|
| Miser 16 CPU core | 184 | 16 | 12 | 45 |
| Miser 16 CPU system | 183 | 16 | 12 | 45 |
| Miser + MUL core | 856 | 16 | 28 | 79 |
| Miser + MUL system | 858 | 16 | 28 | 79 |
| SERV core | 189 | 0 | 6 | 164 |
| SERV system | 199 | 0 | 6 | 166 |
| SERV + C core | 420 | 0 | 21 | 182 |
| SERV + C system | 415 | 0 | 10 | 184 |
| QERV core | 274 | 0 | 12 | 193 |
| QERV system | 287 | 0 | 12 | 195 |
| QERV + C core | 502 | 0 | 27 | 211 |
| QERV + C system | 502 | 0 | 16 | 213 |

Adding the decoder and aligner costs 216 system LUT4s on SERV and 215 on
QERV. Neither configuration needs extra block RAM.

The optional 16 × 16 multiplier uses fabric logic on MachXO2. The complete
system gains 675 LUT4s and 34 flip-flops for the 32-bit product and two
control bits. On [Artix-7](artix7.md#complete-systems), Yosys 0.72 puts the
multiplier in one DSP48E1, adding 19 LUTs and two fabric flip-flops.

## Work done at a common clock

The [three C workloads](../bench/workload.c) use the same source for all CPUs.
The only target-specific C definition is the output port address. The
[compiler driver](../bench/workloads.py) uses miser16cc 1.0 and xPack
RISC-V GCC 15.2.0, both at `-O2`. GCC uses `-mabi=ilp32` with
`-march=rv32i` or `-march=rv32ic` and no startup files or libraries.
SERV and QERV share the RV32I binary. SERV + C and QERV + C share the
RV32IC binary. The code sizes include input generation and result stores
and exclude loader padding.

Each entry below shows **executable bytes / timed cycles**. The runner builds
both Miser images separately and simulates each with its matching RTL.
Neither CRC nor the sum uses multiplication, so enabling `--mul` leaves
all three instruction images unchanged.

| Workload | Checked output | Miser 16 CPU | Miser + MUL | SERV | SERV + C | QERV | QERV + C |
|---|---|---:|---:|---:|---:|---:|---:|
| CRC-16/MODBUS | `DE6C` | 102 / 29,559 | 102 / 29,559 | 148 / 1,244,994 | 108 / 1,263,436 | 148 / 370,282 | 108 / 388,724 |
| CRC-32/ISO-HDLC | `29058C73` | 150 / 61,457 | 150 / 61,457 | 148 / 933,816 | 116 / 955,844 | 148 / 280,204 | 116 / 302,232 |
| Sum 128 × 32-bit words | `250B5340` | 124 / 2,947 | 124 / 2,947 | 128 / 40,560 | 102 / 41,074 | 128 / 12,660 | 102 / 13,174 |

Both CRC loops read the low octets of 256 volatile 16-bit samples with values
0 through 255 and process eight bits per sample. The sum wraps modulo 2³².
Each input buffer occupies 512 bytes. The [Icarus testbench](../bench/workload_tb.sv)
counts rising edges from an accepted `0x55AA` output to the final result write.
This excludes reset, loading and input generation. It includes writing one
16-bit result word for CRC-16 and two for each 32-bit result.

Compared with `d9ccbf7`, CRC-32 drops from 90,850 to 61,457 cycles.
The compiler now shifts a 32-bit value right by one bit inline, passing
the bottom bit of the high word into the top bit of the low word.
The sum loop advances the address by two words per element and drops
from 3,335 to 2,947 cycles. Neither program needs local spill slots.

The sum also generates its input faster. The [code generator](../compiler/src/cg.cpp)
uses the shorter, complemented high constant with subtract-with-carry.
This preserves the carry from the low half and moves the start marker
from cycle 3,211 to 2,698. That saving is outside the timed loop.

At 25 MHz, divide the cycle counts by 25 to get microseconds. CRC-32 takes
2.458 ms on Miser, 37.353 ms on SERV and 11.208 ms on QERV. Enabling
compression cuts the RISC-V image from 148 to 116 bytes and costs another
22,028 cycles on either width. The two CRC loops emphasize shifts and XOR.
These ratios depend on the compiler, data width and loop.

### Why the larger benchmark is separate

CoreMark® needs more memory than the seven RAM blocks on the MachXO2-1200
can provide. Its [separate RTL benchmark](coremark.md) runs all six
configurations with larger memories. The area and Fmax of the systems
above apply only to the 1 KiB instruction and data memories.

Run `make coremark` for the standard and size-optimized builds, including
miser16cc `--compact` and RISC-V GCC `-Os`. GitHub Actions also checks
both performance and validation seeds. CoreMark is a registered trademark
of EEMBC.
