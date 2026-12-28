# Miser, SERV and QERV on the Cmod A7-35T

Default Miser used the fewest physical LUT positions, slices and fabric
flip-flops with both Yosys versions. With Yosys 0.72, the largest of ten
Miser placements used 148 LUT positions. The smallest SERV placement used
172, rising to 331 with compressed instructions enabled.

The target is the Digilent Cmod A7-35T, **XC7A35T-CPG236-1**. The
[pin map](../fpga/artix7/compare.xdc) uses the 12 MHz oscillator on L17,
two buttons, 44 digital GPIOs, eight Pmod pins and five LED signals. This
is a benchmark pinout for the [shared loader and output bus](../fpga/machxo2/compare.v).
It leaves the UART, SRAM and flash alone.

## Core synthesis

The core count sums LUT1 through LUT6 after `synth_xilinx -family xc7 -flatten`.
It excludes RAM and the loader. For SERV and QERV the register RAM interface
remains exposed. The core-only netlists have wide memory buses, so only the
complete systems go through place and route.

| Core | LUTs, native 0.63+194 | LUTs, YoWASP 0.72 | Fabric FFs | CARRY4 | DSP48E1 |
|---|---:|---:|---:|---:|---:|
| Miser 16 CPU | 140 | 144 | 45 | 6 | 0 |
| Miser + MUL | 172 | 162 | 47 | 6 | 1 |
| SERV | 167 | 167 | 164 | 6 | 0 |
| SERV + C | 378 | 359 | 182 | 14 | 0 |
| QERV | 236 | 231 | 193 | 12 | 0 |
| QERV + C | 490 | 427 | 211 | 20 | 0 |

With `MUL=1`, both Yosys versions map the unsigned 16 × 16 product to
one DSP48E1. The fabric FF counts exclude registers inside that block.
The extra LUTs handle instruction decoding and result selection.

Why does Artix-7 help Miser? The [logic function and result multiplexer](../miser16cpu.v)
each use six inputs per bit. Yosys 0.72 mapped each to one LUT6 on Artix-7.
The [MachXO2 area mapping](machxo2.md#how-yosys-settings-affect-area) uses
two LUT4s and a dedicated mux for each logic bit, plus two LUT4s for the
result selector. Across 16 bits that gives **32 LUT6s** on Artix-7 and
**64 LUT4s plus 16 PFUMX cells** on MachXO2. The Artix-7 flow uses the
portable RTL directly.

## Complete systems

Each design has 1 KiB of reloadable code, 1 KiB of data and a 16-bit
output port. Miser uses one 18 Kb RAM for code and one for data, including
both stacks. All four RISC-V builds use two independently writable halfword
banks for code, one block for data and one for registers.

SERV + C and QERV + C enable the RV32IC decoder and instruction aligner
with `COMPRESSED=1` and `ALIGN=1`. With Yosys 0.72, that adds 171 system
LUTs to SERV and 184 to QERV. The [smaller instruction images](machxo2.md#work-done-at-a-common-clock)
leave more space in the same 1 KiB of instruction RAM.

| Yosys | System | Synthesized LUTs | Fabric FFs | RAMB18 | DSP48E1 | Routed LUT positions | Occupied slices |
|---|---|---:|---:|---:|---:|---:|---:|
| Native 0.63+194 | Miser | 141 | 45 | 2 | 0 | 147.5 (146–150) | 52 (49–57) |
| Native 0.63+194 | Miser + MUL | 170 | 47 | 2 | 1 | 169 (167–173) | 55 (50–58) |
| Native 0.63+194 | SERV | 171 | 150 | 4 | 0 | 170.5 (164–175) | 84.5 (78–95) |
| Native 0.63+194 | SERV + C | 366 | 168 | 4 | 0 | 353 (347–357) | 139 (127–149) |
| Native 0.63+194 | QERV | 258 | 175 | 4 | 0 | 272.5 (264–280) | 121 (105–130) |
| Native 0.63+194 | QERV + C | 489 | 193 | 4 | 0 | 506.5 (496–513) | 182.5 (175–197) |
| YoWASP 0.72 | Miser | 146 | 45 | 2 | 0 | 146.5 (144–148) | 51.5 (49–57) |
| YoWASP 0.72 | Miser + MUL | 165 | 47 | 2 | 1 | 164.5 (157–165) | 58.5 (55–63) |
| YoWASP 0.72 | SERV | 178 | 150 | 4 | 0 | 178 (172–183) | 85.5 (79–92) |
| YoWASP 0.72 | SERV + C | 349 | 168 | 4 | 0 | 336.5 (331–345) | 132 (128–139) |
| YoWASP 0.72 | QERV | 244 | 175 | 4 | 0 | 268 (264–273) | 117.5 (102–127) |
| YoWASP 0.72 | QERV + C | 428 | 193 | 4 | 0 | 428 (424–438) | 166.5 (155–172) |

Routed columns show the median (minimum–maximum) for seeds 1 through 10.
Each route uses an integer number of resources. A half in the median comes
from averaging the two middle runs.

The raw nextpnr `SLICE_LUTX` count includes functions that share hardware.
We count each [physical LUT](https://docs.amd.com/r/en-US/ug474_7Series_CLB/Look-Up-Table)
once per slice and letter A–D, including positions used for shift registers.
For example, seed 1 with Yosys 0.72 placed 178 Miser LUT functions in
146 positions across 51 slices. A slice counts once if any resource in it
is occupied.

## Where the LUTs went

The original core used 15 CARRY4s. Short increments and decrements in the
two stack pointers, address register and program counter accounted for ten.
A 17-bit addition used five more to produce a 16-bit sum and a carry flag.
The packer placed single-input LUTs alongside those chains, even for some
constant inputs. That cost was invisible in the synthesis LUT total.

| Miser with Yosys 0.72 | Before | After |
|---|---:|---:|
| Standalone core LUTs | 137 | 144 |
| Complete system LUTs at synthesis | 155 | 146 |
| System CARRY4s | 15 | 6 |
| Single-input LUTs packed with carry chains | 100 | 32 |
| Median physical LUT positions | 187 | 146.5 |
| Median occupied slices | 65 | 51.5 |

The new [RTL](../miser16cpu.v) makes four changes without changing the
instruction encoding, stack depth, port timing or number of clocks per instruction.

- The stack pointers toggle bits through trailing ones on a push and
  trailing zeros on a pop. The address register uses the same increment
  rule, which lets its update logic share LUTs with the load selector.
- The low PC bit toggles directly. Its old value increments the upper
  eight bits through two CARRY4s. Reset, branch and return share a selector.
- The adder keeps conditional inversion inside the carry logic. It derives
  carry-out from the high operand and sum bits, keeping the chain at four
  CARRY4s. The register and the unsigned comparison use the same carry.
- A shared decoder groups the logic functions by operand. Each group
  fits four inputs, which also reduces the cost on MachXO2.

The standalone LUT count rose as the counters moved out of carry chains.
For the complete system, occupied LUT positions fell by 21.7% with 0.72
and 21.1% with 0.63+194. Both runs retained 45 flip-flops and two RAMB18s.
The three [C workloads](machxo2.md#work-done-at-a-common-clock) returned
the same values in the same number of cycles as before.

## Timing limits

All 120 routes passed the 12 MHz check across six configurations,
two Yosys versions and ten seeds per build.
These are **logic-only Fmax estimates in MHz** from the final routing
report. Each entry shows the median and the range over ten seeds.

| Configuration | Native 0.63+194 | YoWASP 0.72 |
|---|---:|---:|
| Miser 16 CPU | 221.035 (198.93–230.73) | 220.63 (209.86–230.41) |
| Miser + MUL | 233.92 (225.99–249.81) | 213.985 (204.75–232.02) |
| SERV | 213.495 (199.36–233.26) | 191.90 (175.13–211.69) |
| SERV + C | 175.575 (167.42–187.37) | 175.195 (147.06–181.88) |
| QERV | 136.095 (120.57–143.58) | 160.42 (147.97–174.49) |
| QERV + C | 139.075 (124.56–149.99) | 151.36 (141.18–164.83) |

The [timing code in this version](https://github.com/openXC7/nextpnr-xilinx/blob/f681eb3a/xilinx/arch.cc#L1175-L1225)
omits block RAM and DSP paths. That leaves out the path from Miser's
instruction RAM through branch selection to the next fetch address
and the DSP48E1 multiplier in Miser + MUL.
The median logic-path estimate changed from 243.52 to 220.63 MHz with
Yosys 0.72 and from 203.17 to 221.04 MHz with 0.63+194. Full-system
maximum frequency, external I/O timing and hardware operation remain
unverified.

## Repeat the comparison offline

Run `make compare-artix7` from the project root with these prerequisites
already available.

- Python 3.9+, Git, Icarus Verilog, native `yosys` 0.63+194 and
  `yowasp-yosys` 0.72 on the host PATH.
- The [pinned SERV checkout](machxo2.md#one-upstream-checkout) in
  `build/serv`. Both widths use the same 13 base RTL files. RV32IC adds
  the ISC fetch aligner and Apache-2.0 decoder from that checkout.
- A running Docker engine with the local Linux AMD64 image
  `openxc7-configured:latest`, its `/opt/openxc7/export.sh` environment,
  nextpnr-xilinx 0.8.2-73-gf681eb3a and the device database
  `/opt/openxc7/chipdb/xc7a35tcpg236-1.bin`.

The [runner](../bench/artix7.py) tests the loader in RTL and synthesizes
both sets of netlists on the host. Docker runs place and route with image
pulls and networking disabled. The runner checks the pin assignments, RAM
layout, write modes, DSP count and final route status. The generated Yosys scripts,
netlists, route logs, `summary.md` and per-seed `results.json` stay under
the ignored `build/compare/xc7/` directory.
