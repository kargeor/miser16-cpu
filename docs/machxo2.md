# Miser 16 CPU, SERV and QERV on MachXO2

Which system takes the least logic, and which finishes a job first? We built
all three for the **LCMXO2-1200HC-6TG100C** and measured three C workloads
that fit in the same on-chip memories. Four Yosys settings use the same CPU RTL.
Timing comes from place and route. Cycle counts come from RTL simulation.

## Automated benchmarks

The [Benchmarks workflow](../.github/workflows/benchmarks.yml) runs on
pushes to `main`, pull requests and manual dispatch. Select a run on
[GitHub Actions](https://github.com/kargeor/miser16-cpu/actions/workflows/benchmarks.yml)
to see the SERV-relative tables. The **cpu-benchmarks** download contains
only `summary.md` and `results.json` and expires after seven days. The JSON
includes all per-seed clocks, compiler versions, code sizes and cycle counts.

After installing the [prerequisites below](#reproduce-the-comparison), run
`make compare-ci` from the repository root. The runner uses YoWASP for
both targets. GitHub uses the Linux x64 build of
[xPack RISC-V GCC 15.2.0](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/tag/v15.2.0-1)
and checks its SHA-256 against the [package manifest](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/blob/v15.2.0-1.1/package.json).
For local runs, use the same release for your platform to reproduce the
RV32I code sizes and counts. Reports go to `build/compare/ci/`.

The suite runs four mappings × three CPUs × ten seeds at 25 MHz.
All routes must meet timing. Each mapping also checks the loader, RAM
layout and mapped Miser core. The three C workloads run once on each CPU
because the RTL is shared across mappings. The Artix-7 step builds core
and system netlists with the same Yosys settings as the [local comparison](artix7.md).
Only the local flow measures routed LUT positions and slices for Artix-7.

The [eight limits](../bench/ci.py) use Miser's results at commit `1626380`.
They cover core and system LUT counts on both targets, MachXO2 packed
sites and the cycle count of each workload. The MachXO2 limits apply to
the default `area` mapping. SERV is the reference for every percentage.
The pass/fail checks use absolute counts so changes to SERV cannot mask
an increase in Miser's resource use or execution time.

## Reproduce the comparison

From the repository root on Linux or macOS, install Python 3.9+, Git, GNU Make,
Icarus Verilog and the [MachXO2 tools](../fpga/machxo2/requirements.txt).
For the full run, add the [compiler build tools](../compiler/README.md#build-and-run)
and a bare-metal RISC-V GCC toolchain with RV32I support, objdump and objcopy.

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
directories contain both program images, instruction listings and simulation logs.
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

The checkout stays outside Miser's Git history. The 13 upstream RTL files
used here carry ISC identifiers. Keep the [upstream copyright and permission notices](https://github.com/olofk/serv/blob/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8/LICENSE)
with any copies. Other files in that repository have their own terms, including
the [Apache-2.0 compressed decoder](https://github.com/olofk/serv/blob/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8/rtl/serv_compdec.v),
which these builds omit. Miser's [MIT license](../LICENSE) covers the local
comparison code.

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
| Stack and register storage | 32 words per stack inside data RAM, leaving 448 words | One extra RAM block for RV32I registers |
| Configuration | A and carry enabled, multiply off, no I/O reads or waits | CSR, compressed instructions and multiply/divide off, register RAM bus width 2 or 8 |
| Memory access | Synchronous reads and same-port write forwarding | Separate instruction and data buses, one-clock acknowledgments |

Equal RAM capacity gives different instruction counts and usable data space.
The benchmark checks the mapped RAMs, including write-first behavior on both
Miser data ports. Both instruction memories ignore read collisions during
loading. The RV data interface ignores read data during stores. Miser reserves
cross-port stack aliases in [ISA 1.0](ISA.md#12-memory-map-data-addresses).

The [loader test](../fpga/machxo2/test_compare.v) checks a RAM round trip
and one write of 42 at port `0x4004`. The RV32I programs clear the second byte
of `0x012A` and must preserve the first. An additional Miser multiply
configuration runs in this test only.

The [equivalence check](../verify/machxo2.ys) takes the mapped Miser core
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

Each row uses one recipe across all three systems. Entries show **packed
COMB sites / median MHz** over seeds 1 through 10 at a 25 MHz target.
YoWASP pairs Yosys 0.72 with nextpnr-machxo2 0.11.1. The native build
pairs Yosys 0.63+194 with nextpnr-machxo2 0.10-26-g764c6a66.

| Yosys | `MAPPING` | Miser 16 CPU | SERV | QERV |
|---|---|---:|---:|---:|
| 0.72 | `stock` | 277 / 67.96 | 234 / 86.97 | 339 / 70.48 |
| 0.72 | `abc` | 255 / 66.85 | 221 / 78.59 | 329 / 64.08 |
| 0.72 | `area` | 217 / 66.21 | 221 / 78.59 | 329 / 64.08 |
| 0.72 | `short` | 213 / 64.74 | 208 / 83.24 | 310 / 64.18 |
| 0.63+194 | `stock` | 258 / 66.96 | 228 / 93.59 | 334 / 70.32 |
| 0.63+194 | `abc` | 254 / 65.80 | 220 / 78.54 | 328 / 66.52 |
| 0.63+194 | `area` | 220 / 67.25 | 220 / 78.54 | 329 / 65.43 |
| 0.63+194 | `short` | 213 / 67.05 | 206 / 85.05 | 310 / 63.24 |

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
| SERV | 221 | 17.3% | 166 | 5 | 78.59 MHz | 70.44–84.01 | 10/10 |
| QERV | 329 | 25.7% | 195 | 5 | 64.08 MHz | 57.62–67.97 | 10/10 |

COMB is nextpnr's packed `TRELLIS_COMB` count including carry logic.
FFs and EBRs are `TRELLIS_FF` and `DP8KC`. Counts include the memory interfaces,
loader and output port. They were constant across all ten seeds.

| Seed | Miser MHz | SERV MHz | QERV MHz |
|---:|---:|---:|---:|
| 1 | 66.23 | 84.01 | 66.02 |
| 2 | 72.63 | 78.72 | 57.62 |
| 3 | 63.95 | 78.46 | 61.04 |
| 4 | 66.20 | 70.44 | 63.64 |
| 5 | 65.13 | 75.38 | 66.04 |
| 6 | 71.18 | 78.75 | 64.52 |
| 7 | 64.00 | 82.42 | 62.26 |
| 8 | 65.17 | 82.08 | 65.85 |
| 9 | 66.52 | 74.39 | 67.97 |
| 10 | 69.51 | 75.53 | 63.07 |

Six Miser critical paths ran from instruction RAM to data RAM and three ran
in the opposite direction. One ran from instruction RAM to the top-of-stack
register. All ten SERV paths and nine QERV paths ended at the register file
write-data register. See each `route-<seed>.json` for endpoints and delays.

### CPU logic before packing

A separate synthesis pass removes the loader, output decoding and memories.
The RV32I builds retain the serial register interface and expose the ports of
`serv_rf_ram`. This excludes both the storage and its register-zero masking
logic. Yosys optimizes each build independently, so the core and system LUT
counts can differ even when the logic around the core is small.

| Design | LUT4 | PFUMX | Two-bit carry cells (CCU2D) | FFs |
|---|---:|---:|---:|---:|
| Miser 16 CPU core | 184 | 16 | 12 | 45 |
| Miser 16 CPU system | 183 | 16 | 12 | 45 |
| SERV core | 189 | 0 | 6 | 164 |
| SERV system | 199 | 0 | 6 | 166 |
| QERV core | 274 | 0 | 12 | 193 |
| QERV system | 287 | 0 | 12 | 195 |

## Work done at a common clock

The [three C workloads](../bench/workload.c) use the same source for all CPUs.
The only target-specific C definition is the output port address. The
[compiler driver](../bench/workloads.py) uses miser16cc 1.0 and xPack
RISC-V GCC 15.2.0, both at `-O2`. GCC targets `-march=rv32i -mabi=ilp32`
without startup files or libraries. SERV and QERV execute identical binaries.
The code sizes include input generation and result stores and exclude loader padding.

| Workload | Checked output | Code bytes, Miser / RV32I | Miser cycles | SERV cycles | QERV cycles |
|---|---|---:|---:|---:|---:|
| CRC-16/MODBUS | `DE6C` | 102 / 148 | 29,559 | 1,244,994 | 370,282 |
| CRC-32/ISO-HDLC | `29058C73` | 192 / 148 | 90,850 | 933,816 | 280,204 |
| Sum 128 unsigned 32-bit words | `250B5340` | 290 / 128 | 3,335 | 40,560 | 12,660 |

Both CRC loops read the low octets of 256 volatile 16-bit samples with values
0 through 255 and process eight bits per sample. The sum wraps modulo 2³².
Each input buffer occupies 512 bytes. The [Icarus testbench](../bench/workload_tb.sv)
counts rising edges from an accepted `0x55AA` output to the final result write.
This excludes reset, loading and input generation. It includes writing one
16-bit result word for CRC-16 and two for each 32-bit result.

At 25 MHz, divide the cycle counts by 25 to get microseconds. CRC-32 takes
3.634 ms on Miser, 37.353 ms on SERV and 11.208 ms on QERV. The RV32I image
is 44 bytes smaller for that workload. For the sum, the RV32I image is
162 bytes smaller. The two CRC loops emphasize shifts and XOR. These
ratios depend on the compiler, data width and loop, and do not predict
performance for arbitrary programs.

### Why the larger benchmark is separate

The local CoreMark® builds exceed the seven RAM blocks on this part.
Miser needs 4,090 instructions and 3,275 data words, and the RV32I performance
image alone has 16,284 bytes of text. A larger-memory RTL simulation cannot
establish throughput for the routed configurations above. CoreMark is a
registered trademark of EEMBC. Its [source and terms](https://github.com/eembc/coremark/blob/main/LICENSE.md)
are separate from this project.
