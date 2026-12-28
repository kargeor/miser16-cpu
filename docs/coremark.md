# CoreMark® in RTL simulation

`make coremark` builds and runs the same 2K workload on six CPU
configurations. The [runner](../bench/coremark.py) tests two compiler
profiles and both performance and validation seeds for **24 executions**
in Verilator. It uses the actual CPU RTL, including the optional multiplier,
compressed instruction decoder and fetch aligner.

These are unofficial simulations. The memories are larger than the
[MachXO2](machxo2.md) and [Artix-7](artix7.md) comparison systems.
In particular, this workload exceeds the MachXO2-1200's on-chip memory.
The measured FPGA resource counts and clock estimates apply to the smaller
systems only.

## Run it

Use Python 3.9+, Git, Make, a C/C++ toolchain, the
[miser16cc build prerequisites](../compiler/README.md#build-and-run),
Verilator 5 and a bare-metal RISC-V GCC toolchain with RV32I, RV32IC,
ILP32, libgcc and binutils. The [workflow](../.github/workflows/benchmarks.yml)
checks the Linux x64 archive of [xPack GCC 15.2.0](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/tag/v15.2.0-1)
against a pinned SHA-256 digest. To repeat this on another platform,
use the same compiler release for your host.

```sh
make coremark
# Override the tool prefix or limit parallel builds and simulations.
RVCC=riscv-none-elf- JOBS=2 make coremark
```

The runner tries `riscv-none-elf-` first, then `riscv64-unknown-elf-`.
It uses up to four workers. Each processor gets a separate Verilator
executable, and each combination of profile, target ISA and seeds
gets its own firmware directory under `build/cm/`. The two RISC-V
datapath widths read the very same image for a given ISA.

Read `build/cm/summary.md` for the tables or `build/cm/results.json` for
the tool versions, source revisions, executable sizes, raw cycles, CRCs
and derived rates. Both reports are in the **coremark-results** artifact
on [GitHub Actions](https://github.com/kargeor/miser16-cpu/actions/workflows/benchmarks.yml)
for seven days. Compiler logs, simulated UART output, generated C++, RTL
dependencies and program images stay in the build directory.

## Source boundaries

The first run fetches external inputs into ignored directories. There are
no submodules. The [local port and simulation files](../bench/cm/) implement
the benchmark interface, RV32 startup, memory layout, console and timer.
The project's MIT license covers these files. The upstream projects retain
their own licenses and notices.

- [CoreMark at 96a71e4](https://github.com/eembc/coremark/tree/96a71e474305e2ba177bcc5427a46f5429582bc8)
  goes in `build/eembc-coremark/`. The runner checks all five C files and
  the header against SHA-256 digests before compilation. It uses the
  unmodified algorithms and the local `core_portme.h` and `core_portme.c`.
  Set `COREMARK=/path/to/coremark` to use a local copy of the same sources.
- [SERV at f200eb2](https://github.com/olofk/serv/tree/f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8)
  goes in `build/serv/`. The runner checks its revision, working tree and
  [license notices](machxo2.md#one-upstream-checkout), including the
  Apache-2.0 compressed decoder.
- The [compiler front end](../compiler/README.md) is verified separately
  under `compiler/fe/`. With these inputs cached, local runs work offline.

## Build profiles

| Target | Standard | Size optimized | Iterations per seed set |
|---|---|---|---:|
| Miser | `-O1` | `-O1 --compact` | 4 |
| Miser + MUL | `-O1 --mul` | `-O1 --compact --mul` | 8 |
| SERV and QERV | `-O3 -march=rv32i` | `-Os -march=rv32i` | 4 |
| SERV + C and QERV + C | `-O3 -march=rv32ic` | `-Os -march=rv32ic` | 4 |

Miser uses `--pw 12 --aw 12 --byte-sizeof` with 8 KiB each of instruction
and data RAM. An 8-bit value occupies a 16-bit memory word. The two stacks
live in data RAM. The multiplier is enabled in both compiler and hardware
for the MUL variant only. Standard mode uses the compiler's small-code
setting so the program fits in 4,096 instructions.

Both RISC-V widths use `-mabi=ilp32 -ffreestanding -nostartfiles -nostdlib`
with libgcc, a [startup stub](../bench/cm/boot.S) and a
[64 KiB shared memory](../bench/cm/memory.ld). Reads receive a response
on the next clock. CSR and multiply/divide are off. The + C variants turn
on both compressed decoding and instruction alignment. The runner verifies
the instruction encoding in the linked disassembly.

Code size is twice the number of Miser instruction words or the byte
length of RV32 `.text`, including linked startup and helpers. It excludes
image padding, read-only data, writable data and stacks. Each profile
uses identical flags for both seed sets apart from the seed selection.
The six-CPU comparison runs without profile training. In both compact
Miser images, the compiler stores 26 words of switch constants in data RAM.
The four tables appear as `.switch` and `.cases` in the program listing.

## Profile-guided inlining experiment

Run `make coremark-profile` to compare standard, compact and profile-guided
builds on Miser and Miser + MUL. This separate experiment needs the Miser
compiler, CoreMark sources and Verilator. It writes
`build/cm-profile/summary.md` and `build/cm-profile/results.json` without
changing the regular comparison reports. The [Benchmarks workflow](../.github/workflows/benchmarks.yml)
runs two training simulations and twelve measured RTL simulations in a
separate job. The **coremark-profile-results** artifact keeps just those
two reports for seven days. Training profiles stay in the build directory.

For each CPU the compiler trains on the 2K validation input. The second
pass uses those counts with [profile-guided inlining](../compiler/docs/user-guide.md#profile-guided-inlining-with-a-code-limit)
and a **5,398-byte** code limit. The runner checks that both seed sets use
the same guided instructions. It compares the simulator and RTL output,
elapsed clocks and checksums on both inputs. Only the separate 2K
performance input contributes to the reported CoreMark/MHz.

Both compact and guided builds must fit in 2,699 instruction words, one
word below the 5,400-byte RV32IC executable. The [runner](../bench/coremark.py)
also checks performance against commit `bec21e3` using unrounded cycle
counts. The limits apply to the same iteration counts and seed sets.

| CPU | Iterations | Compact cycle limit | Guided cycle limit |
|---|---:|---:|---:|
| Miser | 4 | 12,873,970 | 11,358,196 |
| Miser + MUL | 8 | 14,353,859 | 12,463,235 |

## Checks and scoring

Each run uses one context and static allocation. The
[simulation harness](../bench/cm/sim.v) counts clock edges. Reading the
Miser counter's low half latches the high half to make the sample atomic.
The timed interval excludes loading, startup and console printing.

The runner checks the data set, iteration count, exit status, validation
message, elapsed cycles and five CRCs in every run. The Miser compiler
model and Verilator must also agree on UART output and the exact halt
cycle. A hardware simulation that reaches 300 million cycles without
exiting fails.

| Seeds | Seed CRC | List | Matrix | State | Final, 4 iterations | Final, 8 iterations |
|---|---|---|---|---|---|---|
| Performance (0, 0, 0x66) | e9f5 | e714 | 1fd7 | 8e3a | 9f95 | ccd1 |
| Validation (0x3415, 0x3415, 0x66) | 18f2 | e3c1 | 0747 | 8d84 | 19d9 | 5950 |

The simulated CPU and memory clocks are both 1 MHz. Both runs must take
at least ten simulated seconds. We compute **CoreMark/MHz** from the
performance seeds as `iterations × 1,000,000 / timed cycles`. The firmware's
integer iterations-per-second display truncates sub-unit values. The host
uses raw ticks and keeps full precision until display. The projected
25 MHz score multiplies the rate by 25 assuming unchanged cycle counts.
It is independent of the host simulation speed. The six-CPU tables use
SERV as the reference within each build profile. The inlining experiment
compares each Miser variant with its own compact build.

CoreMark is a registered trademark of EEMBC. See the upstream
[run and reporting rules](https://github.com/eembc/coremark/blob/96a71e474305e2ba177bcc5427a46f5429582bc8/README.md#run-rules)
and [terms](https://github.com/eembc/coremark/blob/96a71e474305e2ba177bcc5427a46f5429582bc8/LICENSE.md).
