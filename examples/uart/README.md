# Hello, world! over UART

[hello.c](hello.c) writes the LED pattern `0x0055`, sends the greeting followed by
carriage return and line feed, then waits for the transmitter to finish before
writing `0x00AA`. The last pattern stays on the LEDs until reset.

```mermaid
flowchart LR
    accTitle: Miser 16 CPU example system
    accDescr: Instruction and data RAM connect to the CPU. Its I/O bus drives the LED register and the UART transmitter. The transmitter returns its busy status.
    subgraph SOC["Memory wrapper"]
        CODE[("Instruction RAM<br/>512 × 16")] --> CPU["Miser 16 CPU"]
        DATA[("Data RAM<br/>512 × 16")] <--> CPU
    end
    CPU -->|0xC000| LED["LED register"] --> PINS["16 LED pins"]
    CPU -->|0xC001| TX["UART transmitter"] --> PIN["uart_tx"]
    TX -->|0xC002 · busy| CPU
    classDef ram fill:#d4f4ed,stroke:#168374,color:#0a493e
    classDef core fill:#173b5e,stroke:#68a3d7,color:#fff
    classDef peripheral fill:#fff2cc,stroke:#cb872c,color:#683e07
    class CODE,DATA ram
    class CPU core
    class LED,TX peripheral
```

## Simulate the pins

Use the [compiler build tools](../../compiler/README.md#build-and-run), `awk` and
Icarus Verilog (`iverilog` and `vvp`). Run these commands from the repository root.

```sh
make -s -C examples/uart
make -s -C examples/uart test
make -s -C examples/uart DIV=87 VCD=1
```

The first command builds the compiler, compiles the C program and runs the default
example. The second runs all three configurations. The last saves a waveform at
`build/uart/hello/hello.vcd` with 87 clocks per bit.

| Make target | How it sends each byte | How it loads the program |
|---|---|---|
| `hello` (default) | The busy UART stalls a write through `io_ready` | Initialize instruction RAM from hex |
| `poll` | C checks the busy flag before each write with `IO_WAIT=0` | Initialize instruction RAM from hex |
| `loader` | Same as `hello` | Write instruction RAM through `ld_*` during reset |

The [testbench](uart_tb.sv) reconstructs all 15 bytes from the TX pin, checks the
start and stop bits, and checks the LED sequence. A mismatch or timeout fails
the run. If you change the greeting, update `MESSAGE` in the testbench as well.

## I/O map

The [C header](../../compiler/examples/uart.h) maps these word addresses to volatile
registers. The CPU uses address bit 15 to select I/O and passes the other 15 bits to
the [peripherals](miser16cpu_example.v).

| CPU address | Bus address | Access | Function |
|---|---|---|---|
| `0xC000` | `0x4000` | Write | Set all 16 LED outputs |
| `0xC001` | `0x4001` | Write | Transmit the low eight bits, least significant bit first |
| `0xC002` | `0x4002` | Read | Bit 0 is high from the start bit through the stop bit |
| `0xC003` | `0x4003` | Read | With `ENABLE_RX=1`, wait for a byte and consume it |

The build defines `UART_WAITS` when `IO_WAIT=1`, so `uart_send` can write successive
bytes without polling. With `IO_WAIT=0`, a write while busy loses the byte. All three
configurations enable `IO_READ` so the program can check when the last frame ends.

The [three-pin MachXO2 demo](../../fpga/machxo2/README.md) also enables the receiver.
It needs `IO_READ=1`, `IO_WAIT=1` and at least four clocks per bit. Tie `uart_rx`
high for the default transmit-only example.

## Connect an FPGA

Use [miser16cpu.v](../../miser16cpu.v), [miser16cpu_soc.v](../../rtl/miser16cpu_soc.v)
and [miser16cpu_example.v](miser16cpu_example.v) as the synthesis sources.
Instantiate `miser16cpu_example` in your board top and connect `clk`, synchronous
active-high `rst`, `led` and `uart_tx`. Set the following parameters on that instance.

| Parameter | Value for the default firmware |
|---|---|
| `CODE_FILE` | Path to `build/uart/hello/code.hex` |
| `DATA_FILE` | Path to `build/uart/hello/hello.data.hex`, which contains the greeting |
| `DIV` | System clock frequency divided by baud rate, rounded to a positive integer |

Resolve the image paths from your synthesis tool's working directory. For a
25 MHz clock and 115,200 baud, use `DIV=217`. Set the terminal to eight data bits,
no parity and one stop bit. At that speed the first LED pattern lasts about
1.3 ms. Use the waveform to see both patterns. The simulation default is eight
clocks per bit.

Check that both data RAM ports are write-first after synthesis. A push needs
the new word on the next clock. On MachXO2, look for `WRITETHROUGH` on ports
A and B of both `DP8KC` blocks that implement data RAM.

With `LOADER=0`, tie `ld_we`, `ld_addr` and `ld_data` low. With `LOADER=1`, hold
`rst` high and write one 16-bit word on each rising edge with `ld_we` high. Set
`ld_we` low and keep reset asserted for at least one more rising edge before
starting the CPU. The loader writes only instruction RAM. Reset preserves data RAM.
