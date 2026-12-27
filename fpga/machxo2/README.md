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

Run everything from the repository root. Install the [compiler prerequisites](../../compiler/README.md#build-and-run),
`awk` and Icarus Verilog for simulation. With a native OSS CAD Suite providing
`yosys`, `nextpnr-machxo2`, `ecppack` and `ecpunpack`, run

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

The [testbench](minimal_tb.sv) drives RX and decodes TX using a separate
115200 baud timebase. It checks startup, a short pulse, a bad stop bit,
back-to-back frames, all 256 byte values and the LED.

The [build](synth.py) compiles the firmware and runs Yosys and nextpnr with
all three pins constrained. It unpacks the SRAM image, checks the part, oscillator,
RAM contents and write modes, then repacks it and compares every byte.
The two main outputs are `build/bitstream/swapcase.bit` and
`build/bitstream/summary.md`. The separate `make synth` timing experiment
uses an external clock and automatic pin placement. It produces no bitstream.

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

   ```sh
   openFPGALoader -c "$CABLE" -m build/bitstream/swapcase.bit
   ```

4. Send `a` and expect `A` with the LED on. Send `Z` and expect `z` with the LED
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
