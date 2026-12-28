# Three-pin MachXO2 hardware guide

The [C demo](swapcase.c) waits for a byte, swaps the case of ASCII letters,
sends the result and toggles one LED. It starts quietly. Type `Miser 16!` and
you should see `mISER 16!` with local echo off.

This is a **reference layout for the LCMXO2-1200HC-6TG100C**. The pin numbers
refer to the TQFP100 package. Check your schematic before loading the image.
Simulation, place and route, and a bitstream round trip have been tested.
Physical hardware is unverified.

## Wire the three user pins

All three signals use 3.3 V LVCMOS in bank 3. The [pin constraints](minimal.lpf)
use the TQFP100 column of the [Lattice MachXO2-1200 pinout](https://www.latticesemi.com/view_document?document_id=39442).

| Pin | Pad | FPGA signal | Wiring |
|---:|---|---|---|
| 19 | PL8D | `uart_tx` output | Connect to the adapter's RX input. |
| 18 | PL8C | `uart_rx` input | Connect to the adapter's TX output. The internal pull-up keeps an unconnected input idle. |
| 17 | PL8B | `led` output | Connect through a series resistor to the LED anode. Connect the cathode to ground. |

```text
3.3 V USB-UART               LCMXO2-1200HC
           RX  <-----------  19  TX
           TX  ----------->  18  RX
          GND  ------------  GND
                             17  LED ---- 1 kΩ ---- |>| ---- GND
```

Power the board separately and share ground with the adapter. Leave the
adapter's power lead disconnected. Use 3.3 V logic and avoid 5 V or RS-232
levels. The LED is active high. A 1 kΩ resistor is a starting point for a
high-efficiency red LED. The outputs use the 4 mA drive setting and slow slew.

For a new PCB, supply **VCCIO3 at 3.3 V**. The HC variant can use a common
3.3 V rail for VCC and all I/O banks. Connect all supply and ground pins,
including unused banks, and follow Lattice's [hardware checklist](https://www.latticesemi.com/view_document?document_id=39095)
for decoupling, configuration pull-ups and JTAG wiring. Reserve TMS (90),
TCK (91), TDI (94) and TDO (95). Use a probe compatible with VCCIO0.

## Build and check the image

Run these commands from the repository root on Linux or macOS.
Install the [compiler prerequisites](../../compiler/README.md#build-and-run)
and a native OSS CAD Suite providing `yosys`, `nextpnr-machxo2`, `ecppack` and
`ecpunpack`. The simulation also needs Icarus Verilog.

```sh
make test-board
make bitstream
```

For the [pinned YoWASP toolchain](requirements.txt), use a Python virtual
environment and select the tools explicitly.

```sh
python3 -m pip install --only-binary=:all: -r fpga/machxo2/requirements.txt
make bitstream YOSYS=yowasp-yosys NEXTPNR=yowasp-nextpnr-machxo2
```

The [testbench](minimal_tb.sv) always runs the case-swap program. It uses
`build/test-board/` so it can run independently of the firmware selected for
`make bitstream`. It drives RX and decodes TX using a separate
115200 baud timebase. It checks startup, a short pulse, a bad stop bit,
back-to-back frames, all 256 byte values and the LED.

The [build](synth.py) checks both RAM images against the compiler output
before Yosys optimizes the design. A tiny program can fit entirely in logic.
The two data RAM blocks must still be write-first on both ports. After routing,
the build unpacks the SRAM image, checks the part, oscillator, physical RAM
contents and write modes, then repacks it and compares every byte.
The default image is `build/bitstream/swapcase.bit`. The separate `make synth`
timing experiment uses an external clock and automatic pin placement.

Both builds use the [MachXO2 area settings](area.ys) and the same
[two mapping rules](area_map.v) for the carry chain and logic multiplexer.
These files are specific to the Yosys build. The CPU still works as a
single Verilog file. Each build also runs a [formal check](../../verify/machxo2.ys)
on the default core. Look in `equivalence.log` beside the timing report.
The [benchmark guide](../../docs/machxo2.md#how-yosys-settings-affect-area)
compares the settings on a system with reloadable instruction RAM.

## Build your own C program

Pass one [Miser C](../../compiler/docs/language.md) source file with a `main`
function. Use a relative or absolute path. The [shared compiler driver](../../tools/firmware.py)
adds [uart.h](../../compiler/examples/uart.h) to the include path and defines
`UART_WAITS` for both the RTL runner and the FPGA.

```sh
make run C=compiler/examples/hello.c
make bitstream C=compiler/examples/hello.c
make bitstream C="my programs/blink.c"
```

These builds produce `build/bitstream/hello.bit` and `build/bitstream/blink.bit`.
Sources with the same base name share one output path. A rebuild removes that
image first and publishes its replacement only after verification. The latest
build's `prog.hex`, `prog.data.hex`, `prog.lst` and `summary.md` share the same
directory. Concurrent bitstream builds take turns using it.

Both commands accept the following address widths. Each stack occupies 32 words
in data RAM. If the compiler reports that a program is too large, increase the
corresponding width and use the same setting in simulation.

| FPGA option | Available sizes | Default |
|---|---|---|
| `PW=9`, `10` or `11` | 512, 1,024 or 2,048 instructions | 512 instructions |
| `AW=9` or `10` | 448 or 960 data words after the stacks | 448 data words |

```sh
make run C=compiler/examples/printf.c PW=10
make bitstream C=compiler/examples/printf.c PW=10
```

Include `"uart.h"` to use the board peripherals. Write `LED = 1` to light the
LED on pin 17 and `LED = 0` to turn it off. Read `UART_RX` to wait for a byte
and call `uart_send(byte)` to transmit. For example, this loop echoes every byte
unchanged and displays its low bit.

```c
#include "uart.h"

int main(void) {
    for (;;) {
        unsigned byte = UART_RX;
        LED = byte & 1;
        uart_send(byte);
    }
}
```

Save it as `echo.c`, then try `python3 tools/run_c.py --input 'ABC' echo.c` and
`make bitstream C=echo.c`. On hardware, returning from `main` leaves the CPU
in a self-jump until reconfiguration. The simulation-only cycle counter is absent.

## Try it over JTAG

The [open-source MachXO2 flow](https://github.com/YosysHQ/nextpnr) is experimental.
Use a board that matches the pin map or edit [minimal.lpf](minimal.lpf) to
match the schematic and rebuild. Check the device marking, bank voltages
and whether any other device drives the selected outputs.

1. Connect a compatible JTAG probe and the UART adapter. In a terminal select
   **115200 baud, 8 data bits, no parity, one stop bit**. Turn off local echo,
   hardware flow control and software flow control.
2. Run `openFPGALoader --list-cables` and set `CABLE` to your probe's identifier.
   Inspect the chain with `openFPGALoader -c "$CABLE" --detect`. For this
   single-device example expect ID `0x012BA043`. The ID alone cannot confirm
   the package or board wiring.
3. Once the board and chain match, load the image into **volatile SRAM** with
   [openFPGALoader](https://trabucayre.github.io/openFPGALoader/compatibility/fpga.html).
   For your own program, replace `swapcase.bit` with the filename printed by the build.

   ```sh
   openFPGALoader -c "$CABLE" -m build/bitstream/swapcase.bit
   ```

4. For the default demo, send `a` and expect `A` with the LED on. Send `Z` and expect `z` with the LED
   off. Digits, punctuation, carriage returns and line feeds also toggle the LED.

The SRAM load replaces the running design until reconfiguration or power-off.
It leaves internal flash unchanged. See [Lattice's JTAG guidance](https://www.latticesemi.com/support/answerdatabase/2/1/1/2115).

## Clock and serial timing

The [top module](minimal.v) uses the internal [OSCH oscillator](https://www.latticesemi.com/view_document?document_id=39080)
at a nominal 24.18 MHz. A four-stage shift register holds reset through four
rising edges after configuration. No external clock or reset input is required.
The CPU waits on reads from `0xC003` and writes replies to `0xC001`. The receiver
holds one unread byte. For long transfers, wait for each reply before sending more.

The divider of 210 gives about 115143 baud at nominal frequency. The build
requires a routed Fmax of at least 26 MHz to allow for a fast oscillator.
UART accuracy also depends on how closely the two clocks agree. The
[family data sheet, Table 3.30](https://www.latticesemi.com/view_document?document_id=38834)
specifies ±5.5% oscillator variation for the commercial grade, enough to
cause framing errors with a fixed-rate host.

If characters are garbled, check ground and crossed TX/RX first. Send `u`
repeatedly and probe TX for `U` (0x55), whose transitions are one bit apart.
Aim for 8.68 µs per bit. For a measured bit time, set `DIV` in [minimal.v](minimal.v) to
`round(210 × 8.68 µs / measured bit time)` and rebuild. If no reply is
decodable, try a nearby host baud rate to get a measurable response.
