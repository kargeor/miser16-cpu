<p align="center">
  <img src="docs/logo/logo.png" width="336" alt="Miser 16 CPU logo">
</p>

<h1 align="center">Miser 16 CPU</h1>

<p align="center">A 16-bit FPGA CPU that refuses to spend a single unnecessary LUT!</p>

**One Verilog file. No dependencies.** [`miser16cpu.v`](miser16cpu.v) contains the entire CPU,
including both LUT helpers. It uses plain Verilog-2001 with no includes, generated files or vendor IP.

Miser keeps the top of the stack in a register and lets the FPGA's block RAM supply the other operands.
The default core executes each instruction in **one clock**, including taken branches.

[Two stacks, one RAM](#two-stacks-one-ram) · [Try it yourself](#try-it-yourself) · [Run C in RTL](#run-c-in-rtl) ·
[Hello World on the SoC](#hello-world-on-the-example-soc) · [Three-pin demo](#three-pin-machxo2-demo) ·
[Run C on MachXO2](#run-c-on-machxo2) · [MachXO2 synthesis](#machxo2-synthesis) ·
[Benchmarks](#miser-vs-serv-and-qerv) · [Instruction set](#instruction-set)

## Inside the CPU

The CPU computes three addresses in parallel. On the next clock, instruction RAM and the two
ports of data RAM deliver an instruction and two operands. Both memories are external to the
core and shown in green. The optional I/O and multiply paths are in yellow.

```mermaid
flowchart TB
    accTitle: Miser 16 CPU instruction and data paths
    accDescr: The next PC addresses instruction memory. Two ports of one data RAM supply the return or load operand and the second stack word. Four parallel result paths feed the top-of-stack register.

    PC["Next PC<br/>step, jump, return"] -->|i_addr| I
    MW["Write data<br/>N or PC + 1"] -->|m_wdata| RAM
    MA["Address mux<br/>next RSP, T or A"] -->|m_addr| RAM
    SA["Next SP<br/>±1 or hold"] -->|s_addr| RAM
    T["T · stack top<br/>16-bit register"] -->|s_wdata| RAM

    I[("Instruction RAM · 512 × 16<br/>Single read port<br/>Instruction fetch")]
    RAM[("Data RAM · 512 × 16<br/>Port 1 · data stack<br/>Port 2 · return stack + data")]

    I -->|i_data| D["Decode<br/>16-bit word"]
    D -.-> PC
    RAM -->|m_rdata| Q["Q · operand mux"]
    OPT["I/O read or<br/>product half"] -.-> Q
    RAM -->|"s_rdata = N"| NT["Stack operands<br/>N and T"]
    T --> NT

    D --> LIT["Literal<br/>sign extend"]
    Q --> L["Logic LUT<br/>T, N, Q"]
    NT --> L
    NT --> ADD["N ± T<br/>carry chain"]
    NT --> SHR["Shift T right<br/>sign or zero fill"]
    F["4-to-1 result select<br/>flag override on bit 0"]
    D -.->|select| F
    D -.->|function| L
    LIT --> F
    L --> F
    ADD --> F
    SHR --> F
    F --> NEXT["Next T · 16 bits"]

    classDef ram fill:#d4f4ed,stroke:#168374,color:#0a493e,stroke-width:1.5px
    classDef ctl fill:#ede9fe,stroke:#8067c6,color:#352668
    classDef alu fill:#e3efff,stroke:#4982c8,color:#123866
    classDef operand fill:#173b5e,stroke:#68a3d7,color:#fff
    classDef opt fill:#fff2cc,stroke:#cb872c,color:#683e07,stroke-dasharray:4 3
    class I,RAM ram
    class PC,D,MA,SA,MW ctl
    class L,ADD,SHR,LIT,F alu
    class NT,T,Q,NEXT operand
    class OPT opt
```

**Fetch.** The CPU sends the *next* program counter (`PC`) to instruction memory while it
executes the current instruction. A taken jump puts the target on `i_addr` in time for the
next clock, so there is no extra cycle to fetch the target.

**Execute.** Each logic LUT takes one bit from each of three operands (`T`, `N` and `Q`) plus
three select bits. That fills a six-input LUT exactly. The adder runs in parallel. A second
LUT per bit chooses the logic result, sum, shift or literal. For comparisons, the CPU clears
the upper bits and puts the answer in bit 0.

## Two stacks, one RAM

The **data stack** holds the numbers the CPU works on. The **return stack** remembers where
to resume after a call. Each has its own pointer and RAM port, so the CPU can pop both on the
same clock.

### Push, add and drop

Push `7`, `9` and `40` in that order. Read the four snapshots from left to right.
The **top** of each stack is the dark blue register `T`. The green words live in RAM,
with `N` immediately below `T`. The dashed box shows the stack pointer `SP`.

```mermaid
block-beta
    columns 7
    space:2 t1["T = 2"] space:4
    t0["T = 40"] space n1["N = 40"] space t2["T = 42"] space:2
    n0["N = 9"] push<["Push 2"]>(right) o1["9"] plus<["Add"]>(right) n2["N = 9"] pop<["Drop"]>(right) t3["T = 9"]
    b0["7"] space b1["7"] space b2["7"] space n3["N = 7"]
    s0["Start · SP = 3"] space s1["SP = 4"] space s2["SP = 3"] space s3["SP = 2"]

    classDef tos fill:#173b5e,stroke:#68a3d7,color:#ffffff
    classDef ram fill:#d4f4ed,stroke:#168374,color:#0a493e
    classDef ptr fill:#ede9fe,stroke:#8067c6,color:#352668,stroke-dasharray:4 3
    classDef op fill:#e3efff,stroke:#4982c8,color:#123866
    classDef older fill:#ecfaf5,stroke:#82bfb2,color:#0a493e
    class t0,t1,t2,t3 tos
    class n0,n1,n2,n3 ram
    class b0,b1,b2,o1 older
    class s0,s1,s2,s3 ptr
    class push,plus,pop op
```

1. **Push 2.** The CPU saves 40 in RAM and puts 2 in `T`. Now `N` is 40.
2. **Add.** The CPU replaces 40 and 2 with their sum, 42. The next word down, 9, becomes `N`.
3. **Drop.** The CPU discards 42. Now 9 is on top and 7 is just below it.

Watch the 7 at the bottom. It stays in the same RAM slot throughout. Only the push
writes RAM. Both add and drop decrement `SP` and update `T` without shifting any words in RAM.

### Where the stacks live

| Default data RAM | Words | Use |
|---|---:|---|
| `0x1E0–0x1FF` | 32 | Data stack below the top register, addressed by `SP` on port 1 |
| `0x020–0x1DF` | 448 | Program data, accessed through port 2 |
| `0x000–0x01F` | 32 | Return stack, addressed by `RSP` on port 2 |

Both pointers start at zero and wrap within their own 32-word regions. A push past the
limit overwrites the oldest entry. Keep ordinary loads and stores in the 448-word middle region.

### Add and return in one clock

Start again with empty stacks. Push `40`, then `2`. Now `T` holds 2 and `SP` is 2,
so port 1 reads 40 from `0x1E0 + 2`.
The next instruction, `call 6` at address 2, saves the return address (`PC + 1 = 3`) in
return stack slot 1 and jumps to address 6. The top of the return stack is called `R`.

The routine consists of one instruction, **`+.ret`**. Both rows in the diagram happen together.

```mermaid
flowchart LR
    accTitle: The data and return stacks during an add and return
    accDescr: The data stack holds 2 above 40. The return stack holds address 3. One clock places 42 in T and 3 in the program counter. Both stack pointers decrease by one.
    subgraph DS["Data stack"]
        T["T = 2 · top register"]
        N["N = 40 · RAM 0x1E2"]
    end
    subgraph RS["Return stack"]
        R["R = 3 · RAM 0x001"]
    end
    T --> SUM["Add N + T<br/>SP 2 → 1"]
    N --> SUM
    R --> POP["Return to R<br/>RSP 1 → 0"]
    SUM --> TR["T = 42<br/>New stack top"]
    POP --> PC["PC = 3<br/>Next instruction"]
    classDef ram fill:#d4f4ed,stroke:#168374,color:#0a493e,stroke-width:1.5px
    classDef ctl fill:#ede9fe,stroke:#8067c6,color:#352668
    classDef alu fill:#e3efff,stroke:#4982c8,color:#123866
    classDef operand fill:#173b5e,stroke:#68a3d7,color:#fff
    class N,R ram
    class POP ctl
    class SUM alu
    class T,TR,PC operand
    style DS fill:none,stroke:#168374,stroke-dasharray:5 4
    style RS fill:none,stroke:#8067c6,stroke-dasharray:5 4
```

The adder replaces the two inputs with **42** in `T`. At the same time, the return logic
uses `R` as the next instruction address. Setting the return bit on a normal add changes
its encoding from `0x4860` to `0x48E0` and saves a separate return instruction.

### How loads share the return stack port

Port 2 normally supplies `R` through the operand selector `Q`. A load borrows the port for
one cycle. For example, `ld` sends the address held in `T` to RAM. On the next clock, `qr`
replaces `T` with the word arriving on `Q`. For an array, `lda` reads through the address
register `A` and increments it in the same clock.

Optional I/O reads and either half of a 16 × 16 product also arrive through `Q`.
Because a return and the `jna` branch both need `R`, leave at least one instruction between
a load, store or multiply and either operation. After a store, that instruction must also
avoid reading `Q`.

## Try it yourself

Run the [sum example](examples/asm/b_sum.miser16) from the repository root with Python 3.
The [assembler and simulator](tools/miser16asm.py) use only the Python standard library.

```sh
python3 tools/miser16asm.py examples/asm/b_sum.miser16
```

```text
16 instructions, 60 cycles, T=0, stores=[(64, 78)]
```

The program adds the numbers 1 through 12 and writes **78** to RAM address **64** (`0x40`).
Try changing the last `.word 12` to `.word 22` and run it again. The sum should be **88**.

To see the machine code and generate memory images, run the [hex generator](tools/miser16hex.py).

```sh
python3 tools/miser16hex.py examples/asm/b_sum.miser16 --list -o sum
```

This prints the instruction listing and writes `sum_code.hex` and `sum_data.hex` for Verilog's
`$readmemh`. Each line holds one 16-bit word.

## Run the Verilog

With Python 3.9+ and Icarus Verilog (`iverilog` and `vvp`) on your path, run the same
program on [the CPU](miser16cpu.v) and compare it with the [Python ISA model](verify/spec_model.py).

```sh
python3 tools/runsim.py examples/asm/b_sum.miser16
```

```text
16 instruction words, 60 cycles, 1 data store
RAM[64] = 78
MATCH
```

The [testbench](tools/tb.v) supplies synchronous instruction memory and a dual-port,
write-first data RAM. On each clock, the [checker](tools/runsim.py) compares the current
and next PC, the top of the stack and writes on both RAM ports. The 60 cycles include
the final jump to itself and exclude reset.

Add `--vcd` to save a waveform in `build/runsim/b_sum.vcd`. To run all the assembly
examples and assembler checks, use `python3 verify/run.py`. The
[verification guide](verify/README.md) also covers randomized tests across 67 CPU
configurations and bounded formal checks with Yosys.

## Run C in RTL

Run your own C program on [miser16cpu.v](miser16cpu.v) with Icarus Verilog
(`iverilog` and `vvp`) and the [compiler build tools](compiler/README.md#build-and-run).
From the repository root, try the greeting or the prime sieve.

```sh
make run
make run C=compiler/examples/primes.c
```

The [runner](tools/run_c.py) builds `miser16cc`, compiles the program and loads
both memories in the [UART SoC](examples/uart/miser16cpu_example.v). The
[testbench](tools/run_c_tb.sv) decodes bytes from the TX pin to standard output.
The default [hello.c](compiler/examples/hello.c) prints `Hello from C`, sets the
LEDs to `0x00AA` and returns zero. The sieve returns **46**, the number of primes below 200.

Save this as `my.c` and run `make run C=my.c`. The runner adds the directory
containing [uart.h](compiler/examples/uart.h) to the include path.

```c
#include "uart.h"

int main(void) {
    LED = 0x002a;
    uart_send('A');
    uart_send('\n');
    return 42;
}
```

The final LED value, clock count and signed return value (`T = 42`) go to standard
error. A nonzero return value from `main` still counts as a successful simulation.

Use the Python command for serial input, larger programs or waveforms.

```sh
python3 tools/run_c.py --input 'Miser 16!' fpga/machxo2/swapcase.c
python3 tools/run_c.py --pw 10 compiler/examples/printf.c
python3 tools/run_c.py --vcd compiler/examples/hello.c
```

The first command prints `mISER 16!` and stops when the program asks for another
byte. The second doubles instruction RAM to 1,024 words. The third saves
`build/run_c/hello.vcd`. See the [runner guide](compiler/docs/user-guide.md#run-c-in-rtl)
for multiple source files, input files, the cycle limit and CPU options.

### C compiler and built-in simulator

The optional [miser16cc compiler](compiler/README.md) turns C into two memory images and
an assembly listing. Run [Hello from C](compiler/examples/hello.c) in its built-in simulator
from the repository root.

```sh
make -C compiler -j4
./compiler/miser16cc compiler/examples/hello.c -o compiler/build/hello --run
```

The first compiler build fetches and verifies a pinned widcc front end.
The [build guide](compiler/README.md#where-the-c-front-end-comes-from) covers offline builds.
On Miser, `char`, `int` and pointers each occupy one 16-bit word.
See [supported C features](compiler/docs/language.md) for details.

## Hello, world! on the example SoC

The [example SoC](examples/uart/miser16cpu_example.v) connects Miser to two
[512 × 16 memories](rtl/miser16cpu_soc.v), a 16-bit LED register and an 8N1 UART
transmitter. The standalone CPU still fits in [one Verilog file](miser16cpu.v).

With the [compiler prerequisites](compiler/README.md#build-and-run) and Icarus Verilog
installed, run this command from the repository root.

```sh
make -s -C examples/uart
```

It compiles [hello.c](examples/uart/hello.c), initializes both memories and simulates
the complete system. The [testbench](examples/uart/uart_tb.sv) decodes the serial
bits on `uart_tx` and watches the LED pins. Look for these lines in the output.

```text
LED = 0x0055
Hello, world!
LED = 0x00aa
PASS
```

The LEDs change to `0x00AA` once the last stop bit has gone out. Run
`make -C examples/uart test` to try hardware wait states, software polling and
the program loader. The [SoC guide](examples/uart/README.md) covers the I/O
addresses, waveforms and baud rate.

## Three-pin MachXO2 demo

Type `Hello, FPGA!` at **115200 baud, 8N1** and the CPU sends back `hELLO, fpga!`.
The [C program](fpga/machxo2/swapcase.c) swaps the case of ASCII letters, passes
all other bytes through and toggles the LED for each byte.

The [hardware top](fpga/machxo2/minimal.v) runs on the internal oscillator of
the **LCMXO2-1200HC-6TG100C**. It resets itself at startup and needs just three user pins.

| Signal | TG100 pin | Connect to |
|---|---:|---|
| TX | 19 | 3.3 V USB-UART RX |
| RX | 18 | 3.3 V USB-UART TX |
| LED | 17 | Series resistor and LED to ground |

Check the [reference pinout](fpga/machxo2/minimal.lpf) against your board first.
The [hardware guide](fpga/machxo2/README.md) covers power, common ground, tools,
JTAG loading and oscillator tolerance.

```sh
make test-board   # Simulate all 256 byte values at the UART pins
make bitstream    # Generate and verify build/bitstream/swapcase.bit
```

## Run C on MachXO2

Use the same C file for simulation and hardware. With the [MachXO2 build tools](fpga/machxo2/README.md#build-and-check-the-image)
installed, try the [`my.c` example above](#run-c-in-rtl).

```sh
make run C=my.c          # Simulate the program on the Verilog CPU
make bitstream C=my.c    # Build and verify build/bitstream/my.bit
```

The build compiles your program, initializes both RAMs and routes the three-pin
design. Load **`build/bitstream/my.bit`** into volatile SRAM using the
[JTAG instructions](fpga/machxo2/README.md#try-it-over-jtag). Open the serial
terminal at **115200 baud, 8N1** before loading to catch the startup message.
The example prints `A` once. Only bit 0 of `LED` drives the physical LED.

The default configuration fits 512 instructions and 448 data words plus the
two stacks. Increase the instruction address width for a larger program.

```sh
make bitstream C=compiler/examples/printf.c PW=10    # build/bitstream/printf.bit
```

See the [firmware guide](fpga/machxo2/README.md#build-your-own-c-program) for
memory sizes and UART I/O. Building an image leaves the FPGA untouched.
Simulation and bitstream checks have passed. Physical board testing is still pending.

## MachXO2 synthesis

For a separate timing experiment, `make synth` routes the [Hello World SoC](fpga/machxo2/hello.v)
on a **Lattice LCMXO2-1200HC-6TG100C**. The target is 25 MHz with a 115,200 baud UART.
With the [compiler prerequisites](compiler/README.md#build-and-run), `awk`, Yosys
and `nextpnr-machxo2` on your path, run this from the repository root.

```sh
make synth
```

To use the same [pinned tools](fpga/machxo2/requirements.txt) as GitHub Actions, run the
following commands in a Python virtual environment.

```sh
python3 -m pip install --only-binary=:all: -r fpga/machxo2/requirements.txt
make synth YOSYS=yowasp-yosys NEXTPNR=yowasp-nextpnr-machxo2
```

One run with Yosys 0.72, nextpnr 0.11.1 and seed 1 gave these results for the entire
SoC, including both memories, UART and LEDs. Tool versions and placement affect the results.

| Packed logic sites | Flip-flops | Block RAMs | Post-route Fmax | Setup slack at 25 MHz |
|---:|---:|---:|---:|---:|
| 274 / 1,280 | 84 / 1,280 | 3 / 7 | 50.06 MHz | +20.02 ns |

The [MachXO2 mapping](fpga/machxo2/area.ys) used 228 LUT4s, 16 dedicated muxes
and 16 carry cells before packing. The packed site count includes carry logic.
One block RAM holds instructions and two hold data and stacks.
Both `make synth` and `make bitstream` [check the default CPU mapping against the RTL](verify/machxo2.ys).
The build fails if either data RAM port loses write-first behavior or timing misses 25 MHz.

Read `build/synth/summary.md` for the slowest clocked path and its routing delay.
Each [GitHub Actions run](https://github.com/kargeor/miser16-cpu/actions/workflows/tests.yml)
shows the summary and keeps the **machxo2-reports** download for seven days.
It includes the Yosys cell counts (`stats.json`), nextpnr utilization and timing
(`report.json`) and both tool logs.

Only the [clock pin](fpga/machxo2/hello.lpf) is fixed. The other pins are placed
automatically. These estimates cover internal timing only. A board build needs
its own pin assignments and I/O constraints.

## Miser vs SERV and QERV

[![Benchmark status](https://github.com/kargeor/miser16-cpu/actions/workflows/benchmarks.yml/badge.svg?branch=main)](https://github.com/kargeor/miser16-cpu/actions/workflows/benchmarks.yml)

The default Miser system uses **8.0% fewer LUT4s on MachXO2** and
**18.0% fewer synthesized LUTs on Artix-7** than SERV. On the standard
CoreMark® build, Miser completes **15.40× as many iterations per clock**.
The smallest CoreMark executable comes from SERV + C and QERV + C with
GCC `-Os`.

**SERV is the reference for the six-CPU tables.** Positive percentages mean fewer resources,
cycles or bytes, or a higher clock rate or throughput. Each difference
uses SERV's unrounded value as the denominator. Where SERV uses zero
DSPs, we show counts only.

- **Miser + MUL** enables the optional unsigned 16 × 16 multiplier.
- **SERV** and **QERV** run RV32I with one-bit and four-bit datapaths.
  **SERV + C** and **QERV + C** add the RV32IC decoder and instruction
  fetch aligner. Each pair shares one executable per build.

[GitHub Actions](https://github.com/kargeor/miser16-cpu/actions/workflows/benchmarks.yml)
runs three benchmark jobs on pushes to `main`, pull requests and manual runs.
Each job publishes a summary and keeps Markdown and JSON reports for seven days.

| Run locally | What runs in Actions | Artifact |
|---|---|---|
| [`make compare-ci`](docs/machxo2.md#automated-benchmarks) | 240 MachXO2 routes, Artix-7 synthesis, 18 small C simulations and [11 regression checks](bench/ci.py) | `cpu-benchmarks` |
| [`make coremark`](docs/coremark.md) | Six configurations × two build profiles × two seed sets in Verilator | `coremark-results` |
| [`make coremark-profile`](docs/coremark.md#profile-guided-inlining-experiment) | Train on validation data, then test standard, compact and guided builds on both Miser variants | `coremark-profile-results` |

The runners fetch pinned external sources into ignored directories.
[CoreMark](docs/coremark.md#source-boundaries), [SERV and QERV](docs/machxo2.md#one-upstream-checkout)
keep their upstream terms. The standalone CPU still needs only [`miser16cpu.v`](miser16cpu.v).

### MachXO2

Each FPGA system has 1 KiB of reloadable instruction RAM, 1 KiB of data
RAM and a 16-bit output port. Core counts exclude memory and the loader.
Both FPGA tables use Yosys 0.72 and medians over ten placement seeds.

On the **LCMXO2-1200HC-6TG100C**, all six configurations met 25 MHz on
every seed. The optional multiplier uses fabric logic here, adding
**675 system LUT4s**. Enabling compressed instructions adds 216 system
LUT4s to SERV and 215 to QERV.

| MachXO2 | SERV (ref.) | Miser 16 CPU | Miser + MUL | QERV | SERV + C | QERV + C |
|---|---:|---:|---:|---:|---:|---:|
| Core LUT4s | 189 | 184 (+2.6%) | 856 (−352.9%) | 274 (−45.0%) | 420 (−122.2%) | 502 (−165.6%) |
| System LUT4s | 199 | 183 (+8.0%) | 858 (−331.2%) | 287 (−44.2%) | 415 (−108.5%) | 502 (−152.3%) |
| Packed sites | 221 | 217 (+1.8%) | 928 (−319.9%) | 329 (−48.9%) | 449 (−103.2%) | 556 (−151.6%) |
| Flip-flops | 166 | 45 (+72.9%) | 79 (+52.4%) | 195 (−17.5%) | 184 (−10.8%) | 213 (−28.3%) |
| Block RAMs | 5 | 3 (+40.0%) | 3 (+40.0%) | 5 (0.0%) | 5 (0.0%) | 5 (0.0%) |
| Median Fmax (MHz) | 78.59 | 66.21 (−15.7%) | 50.07 (−36.3%) | 64.08 (−18.5%) | 61.93 (−21.2%) | 61.26 (−22.0%) |

Yosys counts LUT4s before packing. Packed sites include carry logic.
All six use the same ABC settings. Two [Miser-specific rules](fpga/machxo2/area_map.v)
map the logic selector to dedicated muxes and fold subtraction into
the carry chain. These changes and the ABC settings cut default Miser's
packed logic from 277 to 217 sites.

<details>
<summary>Compare stock Yosys and alternative MachXO2 settings</summary>

| Setting and metric | SERV (ref.) | Miser 16 CPU | Miser + MUL | QERV | SERV + C | QERV + C |
|---|---:|---:|---:|---:|---:|---:|
| Stock system LUT4s | 212 | 243 (−14.6%) | 899 (−324.1%) | 297 (−40.1%) | 412 (−94.3%) | 521 (−145.8%) |
| Stock packed sites | 234 | 277 (−18.4%) | 969 (−314.1%) | 339 (−44.9%) | 446 (−90.6%) | 575 (−145.7%) |
| Stock median Fmax (MHz) | 86.97 | 67.96 (−21.9%) | 51.32 (−41.0%) | 70.48 (−19.0%) | 71.83 (−17.4%) | 61.86 (−28.9%) |
| ABC only, packed sites | 221 | 255 (−15.4%) | 961 (−334.8%) | 329 (−48.9%) | 449 (−103.2%) | 556 (−151.6%) |
| Short adders, packed sites | 208 | 213 (−2.4%) | 923 (−343.8%) | 310 (−49.0%) | 421 (−102.4%) | 523 (−151.4%) |

The lead depends on the mapping. With short adders in LUTs, SERV used
five fewer sites than Miser. Native Yosys 0.63+194 tied the two at 220
sites with the default area settings. See [all four mappings](docs/machxo2.md#how-yosys-settings-affect-area)
for both toolchains.

</details>

### Artix-7

On the **Cmod A7-35T** (XC7A35T-CPG236-1), Miser used **17.7% fewer
physical LUT positions** and **39.8% fewer slices** than SERV. Enabling
MUL adds 19 synthesized system LUTs and one DSP48E1. Even with MUL,
Miser uses 7.6% fewer routed LUT positions than SERV.

| Artix-7 | SERV (ref.) | Miser 16 CPU | Miser + MUL | QERV | SERV + C | QERV + C |
|---|---:|---:|---:|---:|---:|---:|
| Core LUTs | 167 | 144 (+13.8%) | 162 (+3.0%) | 231 (−38.3%) | 359 (−115.0%) | 427 (−155.7%) |
| System LUTs | 178 | 146 (+18.0%) | 165 (+7.3%) | 244 (−37.1%) | 349 (−96.1%) | 428 (−140.4%) |
| Routed LUT positions | 178 | 146.5 (+17.7%) | 164.5 (+7.6%) | 268 (−50.6%) | 336.5 (−89.0%) | 428 (−140.4%) |
| Occupied slices | 85.5 | 51.5 (+39.8%) | 58.5 (+31.6%) | 117.5 (−37.4%) | 132 (−54.4%) | 166.5 (−94.7%) |
| Fabric flip-flops | 150 | 45 (+70.0%) | 47 (+68.7%) | 175 (−16.7%) | 168 (−12.0%) | 193 (−28.7%) |
| RAMB18 blocks | 4 | 2 (+50.0%) | 2 (+50.0%) | 4 (0.0%) | 4 (0.0%) | 4 (0.0%) |
| DSP48E1 blocks | 0 | 0 | 1 | 0 | 0 | 0 |
| Logic-only Fmax (MHz) | 191.9 | 220.63 (+15.0%) | 213.985 (+11.5%) | 160.42 (−16.4%) | 175.195 (−8.7%) | 151.36 (−21.1%) |

The first two rows count LUTs at synthesis. Routed positions count each
physical LUT once even when two functions share it. **Artix-7 timing is
partial.** The [router skips block RAM and DSP paths](docs/artix7.md#timing-limits),
so these estimates cannot establish the maximum CPU clock. See the
[Artix-7 guide](docs/artix7.md) for both Yosys versions and the offline
Docker setup for `make compare-artix7`. Artix-7 routing runs locally.

### C workloads at the same clock

The [same C loops](bench/workload.c) run on each configuration in RTL
simulation. Both CRCs process 256 bytes. The sum adds 128 unsigned 32-bit
words. Timing starts at the marker write and ends at the final result
write. At 25 MHz, CRC-32 takes 2.46 ms on Miser and 37.35 ms on SERV.

| Timed cycles | SERV (ref.) | Miser 16 CPU | Miser + MUL | QERV | SERV + C | QERV + C |
|---|---:|---:|---:|---:|---:|---:|
| CRC-16 | 1,244,994 | 29,559 (+97.6%) | 29,559 (+97.6%) | 370,282 (+70.3%) | 1,263,436 (−1.5%) | 388,724 (+68.8%) |
| CRC-32 | 933,816 | 61,457 (+93.4%) | 61,457 (+93.4%) | 280,204 (+70.0%) | 955,844 (−2.4%) | 302,232 (+67.6%) |
| Sum 128 words | 40,560 | 2,947 (+92.7%) | 2,947 (+92.7%) | 12,660 (+68.8%) | 41,074 (−1.3%) | 13,174 (+67.5%) |

### Executable code size in bytes

We count two bytes per Miser instruction and the linked `.text` section
on RISC-V. These sizes exclude data, stacks and loader padding. All three
loops use `-O2` and produce identical Miser binaries with and without
`--mul` because none needs multiplication.

| Code bytes | SERV (ref.) | Miser 16 CPU | Miser + MUL | QERV | SERV + C | QERV + C |
|---|---:|---:|---:|---:|---:|---:|
| CRC-16 | 148 | 102 (+31.1%) | 102 (+31.1%) | 148 (0.0%) | 108 (+27.0%) | 108 (+27.0%) |
| CRC-32 | 148 | 150 (−1.4%) | 150 (−1.4%) | 148 (0.0%) | 116 (+21.6%) | 116 (+21.6%) |
| Sum 128 words | 128 | 124 (+3.1%) | 124 (+3.1%) | 128 (0.0%) | 102 (+20.3%) | 102 (+20.3%) |

The compiler now [inlines the one-bit shift in CRC-32 and simplifies array indexing](docs/machxo2.md#work-done-at-a-common-clock).
CRC-32 takes **32.4% fewer cycles** than in `d9ccbf7`. The sum fits in
**124 bytes**, four bytes less than SERV. Both programs keep their
temporaries on the hardware stacks without spilling to local RAM.

Use `make compare` for the MachXO2 and C results, or `make compare-area`
for hardware only. Add `MAPPING=stock`, `abc` or `short` to try the other
settings. The [benchmark guide](docs/machxo2.md) covers prerequisites,
compiler flags and per-seed timing. The three-pin UART demo uses a different circuit.

### CoreMark per MHz and total score

Run [`make coremark`](docs/coremark.md) to reproduce these unofficial RTL
results. Each build passes the 2K performance and validation seeds.
The performance run gives **CoreMark/MHz** as
`iterations × 1,000,000 / timed cycles`. The projected total multiplies
that rate by 25 for iterations per second at a common 25 MHz.

These programs require **larger memories** than the routed systems above.
They exceed the MachXO2-1200's on-chip capacity. The projections assume
unchanged memory latency in cycles and are independent of the FPGA Fmax estimates.

**Standard builds** use miser16cc 1.0 `-O1` and RV32 GCC 15.2.0 `-O3`.
Enabling MUL raises Miser's throughput per clock by 93.2%.

| CPU | Code bytes | CoreMark/MHz | Projected at 25 MHz | Throughput vs SERV |
|---|---:|---:|---:|---:|
| SERV | 16,844 (ref.) | 0.024182 | 0.605 | 1.00× (ref.) |
| Miser | 8,188 (+51.4%) | 0.398643 | 9.966 | 16.49× (+1,548.5%) |
| Miser + MUL | 8,188 (+51.4%) | 0.769992 | 19.250 | 31.84× (+3,084.2%) |
| QERV | 16,844 (0.0%) | 0.079379 | 1.984 | 3.28× (+228.3%) |
| SERV + C | 11,968 (+28.9%) | 0.024040 | 0.601 | 0.99× (−0.6%) |
| QERV + C | 11,968 (+28.9%) | 0.077876 | 1.947 | 3.22× (+222.0%) |

**Size-optimized builds** add `--compact` for Miser and use GCC `-Os`.
Both Miser builds now fit below RV32IC’s **5,400 bytes** without training.
Miser saves **74 bytes** and Miser + MUL saves **116 bytes**. The compiler
shares repeated loop bodies and stack operations and combines adjacent
word accesses. Switch tables use 26 words (52 bytes) of data RAM. As on
RISC-V, the code sizes below exclude data and stacks.

| CPU | Code bytes | CoreMark/MHz | Projected at 25 MHz | Throughput vs SERV |
|---|---:|---:|---:|---:|
| SERV | 8,136 (ref.) | 0.021189 | 0.530 | 1.00× (ref.) |
| Miser | 5,326 (+34.5%) | 0.314647 | 7.866 | 14.85× (+1,384.9%) |
| Miser + MUL | 5,284 (+35.1%) | 0.561790 | 14.045 | 26.51× (+2,551.3%) |
| QERV | 8,136 (0.0%) | 0.069481 | 1.737 | 3.28× (+227.9%) |
| SERV + C | 5,400 (+33.6%) | 0.021019 | 0.525 | 0.99× (−0.8%) |
| QERV + C | 5,400 (+33.6%) | 0.067680 | 1.692 | 3.19× (+219.4%) |

#### Profile-guided inlining under 5,400 bytes

The linker spends the remaining 72 bytes on Miser and 114 bytes on
Miser + MUL to inline frequently executed code. Both guided images use
**5,398 bytes** (2,699 instructions), one instruction below the RV32IC
code size.
[`make coremark-profile`](docs/coremark.md#profile-guided-inlining-experiment)
trains on the validation input and measures throughput on the performance
input. Both inputs run the same guided instruction image in RTL.

| CPU | Compact → guided bytes | Compact CoreMark/MHz | Guided CoreMark/MHz | Gain vs compact | Guided at 25 MHz (projected) |
|---|---:|---:|---:|---:|---:|
| Miser | 5,326 → 5,398 | 0.314647 | 0.352673 | +12.1% | 8.817 |
| Miser + MUL | 5,284 → 5,398 | 0.561790 | 0.647303 | +15.2% | 16.183 |

Each gain uses that CPU’s compact build as its baseline. Compared with
[commit 18](https://github.com/kargeor/miser16-cpu/commit/bec21e3b7055a0ee0ef52b9a24d3d403104de1d2),
both guided images save **600 bytes**. CoreMark/MHz rose **0.14%** on
Miser and **0.84%** with MUL. The CPU and ISA 1.0 are unchanged.

See the [CoreMark guide](docs/coremark.md) for memory sizes, iterations,
compiler flags, CRCs and source verification. CoreMark is a registered
trademark of EEMBC.

## Connect the core

Copy [`miser16cpu.v`](miser16cpu.v) into your design and instantiate `miser16cpu`.
This Icarus Verilog command checks the file on its own.

```sh
iverilog -g2001 -tnull -s miser16cpu miser16cpu.v
```

| Interface | Default configuration |
|---|---|
| Clock and reset | Rising-edge `clk`, synchronous active-high `rst`. Execution starts at address 0. |
| Instruction memory | 512 × 16, synchronous read. `i_addr` is the **next** PC. |
| Data memory | 512 × 16, true dual port, one-cycle reads, **write-first on both ports**. |
| I/O | Writes enabled. Tie `io_rdata` to zero and `io_ready` high with reads and waits disabled. |

On a write, the same port must present the **new word** during the next cycle.
An extra output register would delay `N` by one clock.

## Instruction set

The [ISA 1.0 specification](docs/ISA.md) defines the instruction encodings, stack behavior,
memory access rules, calling convention and I/O timing.

The default core has **36 named single-word instructions** — one literal, four branches
and 31 ALU instructions. Enabling `MUL` adds `mul` and `mulh` for **38**.
The tables count `q` and `r@` once because they share an encoding. Operand values
and the `.ret` suffix do not change the count.

The ALU format combines a function, stack changes and memory access in one 16-bit word.
Some legal combinations have no assembler name.

The default core enables `HAS_A` and `HAS_CARRY`. Disabling `HAS_A` removes `jna`, `lda`
and `a!`. Disabling `HAS_CARRY` removes `+c` and `-c`.

Read the stack from left to right with the **top on the right**. For example, `a b → b a`
swaps the top two words. A dash means no words on that side of the operation.

### Literals and branches

| Instruction | Hex | Data stack | Effect |
|---|---|---|---|
| `lit n` | `8000–FFFF` | `– → n` | Push a signed 15-bit constant from −16,384 to 16,383. |
| `jmp t` | `0ttt` | Unchanged | Jump to address `t`. |
| `jz t` | `1ttt` | `x → –` | Pop `x` and jump if it was zero. |
| `call t` | `2ttt` | Unchanged | Push `PC + 1` onto the return stack and jump to `t`. |
| `jna t` | `3ttt` | Unchanged | Jump if `A` differs from the low `AW` bits of `R`. |

`ttt` is a 12-bit word address that must fit the configured instruction memory.
The assembler builds constants outside the single-word literal range with two or three instructions.

### Data stack

| Instruction | Hex | Data stack | Effect |
|---|---|---|---|
| `nop` | `4000` | Unchanged | Advance to the next instruction. |
| `dup` | `4020` | `a → a a` | Copy the top word. |
| `over` | `4120` | `a b → a b a` | Copy the second word to the top. |
| `swap` | `4140` | `a b → b a` | Exchange the top two words. |
| `drop` | `4160` | `a → –` | Discard the top word. |
| `nip` | `4060` | `a b → b` | Discard the second word. |

### Arithmetic, logic and comparisons

| Instruction | Hex | Data stack | Effect |
|---|---|---|---|
| `+` | `4860` | `a b → a+b` | Add. |
| `-` | `4960` | `a b → a-b` | Subtract the top word from the second. |
| `+c` | `4A60` | `a b → a+b+C` | Add with carry. |
| `-c` | `4B60` | `a b → a-b-(1-C)` | Subtract with borrow. |
| `and` | `4360` | `a b → a AND b` | Bitwise AND. |
| `or` | `4460` | `a b → a OR b` | Bitwise OR. |
| `xor` | `4560` | `a b → a XOR b` | Bitwise exclusive OR. |
| `invert` | `4600` | `a → ~a` | Flip every bit. |
| `u2/` | `5000` | `a → a >> 1` | Shift right and fill with zero. |
| `2/` | `5100` | `a → a >> 1` | Shift right and preserve the sign. |
| `<` | `5960` | `a b → flag` | Test `a < b` as signed integers. |
| `u<` | `5B60` | `a b → flag` | Test `a < b` as unsigned integers. |
| `0=` | `5D00` | `a → flag` | Test for zero. |
| `0<>` | `5F00` | `a → flag` | Test for a nonzero value. |

Comparisons produce 1 for true and 0 for false. The four arithmetic operations update
the carry bit `C`. After subtraction, `C = 1` means no borrow.

### Memory and I/O

| Instruction | Hex | Data stack | Effect |
|---|---|---|---|
| `ld` | `4008` | `addr → addr` | Start a read at `addr`. The result reaches `Q` next clock. |
| `lda` | `4009` | Unchanged | Start a RAM read at `A`, then increment `A`. |
| `qr` | `4200` | `x → Q` | Replace the top word with `Q`. |
| `q` / `r@` | `4220` | `– → Q` | Push `Q`. The name `r@` describes the usual case where `Q` holds `R`. |
| `!` | `4170` | `x addr → x` | Store `x` at `addr` and keep the value. |
| `!a` | `4070` | `x addr → addr` | Store `x` at `addr` and keep the address. |
| `a!` | `4178` | `addr → –` | Pop the address into `A`. |

With I/O enabled, addresses `0x8000–0xFFFF` select the I/O bus. Loads through `A` always use RAM.

### Return stack

| Instruction | Hex | Data stack | Effect |
|---|---|---|---|
| `r>` | `4224` | `– → Q` | Push `Q` and pop the return stack. Normally `Q` holds `R`. |
| `n>r` | `4062` | `a b → b` | Move the second data word to the return stack. |
| `rdrop` | `4004` | Unchanged | Discard the top return stack word. |
| `exit` | `4080` | Unchanged | Pop the return address into the PC. |

### Optional multiply

| Instruction | Hex | Data stack | Effect with `MUL = 1` |
|---|---|---|---|
| `mul` | `4019` | `a b → a b` | Supply the low 16 bits of `a × b` on `Q` next clock. |
| `mulh` | `401D` | `a b → a b` | Supply the high 16 bits of the unsigned product on `Q` next clock. |

### Assembler shortcuts

The [`.ret` suffix](#add-and-return-in-one-clock) sets a bit on an eligible ALU instruction.
For example, `+.ret` adds and returns in one word. The shortcuts below each emit **two**
instructions and are separate from the counts above.

| Shortcut | Hex words | Effect |
|---|---|---|
| `@` | `4008 4200` | Load from the address on top of the stack and replace it with the value. |
| `@+` | `4009 4220` | Load through `A`, increment `A` and push the value. |
| `*` | `4019 4260` | Replace both operands with the low half of the product. Requires `MUL`. |
| `*h` | `401D 4260` | Replace both operands with the unsigned high half. Requires `MUL`. |

## License

[MIT](LICENSE) © 2026-Present Miser 16 CPU contributors
