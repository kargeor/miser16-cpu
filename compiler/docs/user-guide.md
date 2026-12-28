# User guide

## Build

```sh
cd compiler
make -j4
```

This needs Python 3.9 or newer, a C11 compiler, a C++17 compiler and GNU Make. The first build fetches the
[widcc front end](../README.md#where-the-c-front-end-comes-from) unless you supply a local archive. The result is one program,
`miser16cc`. It includes the library headers and defines `__MISER16CPU__` as `1` for target-specific code.

It has been built with gcc 13 and with clang 18 with both libstdc++ and libc++ (the C++ library of macOS) on Linux.
It also builds on Apple silicon with Apple Clang 17.

## From C to a running system

```
./miser16cc prog.c -o prog              # default core: PW = 9, AW = 9
./miser16cc prog.c -o prog --run        # the same, then run it on the built-in model
```

| File | Contents |
|---|---|
| `prog.hex` | instructions, one 16-bit word per line, starting at address zero |
| `prog.data.hex` | initial data RAM contents, including variables and strings |
| `prog.lst` | listing with addresses, labels, and the address of every variable |

Use Verilog's `$readmemh` to load the two images into separate instruction and data memories.
The [core interface](../../README.md#connect-the-core) describes the required memory timing.

**Match the compiler options to the core parameters.**

| Core parameter | Option | Default |
|---|---|---|
| `PW` (code address bits, 9 to 12) | `--pw N` | 9: 512 instructions |
| `AW` (data address bits, 9 to 14) | `--aw N` | 9: 512 words, 448 of them for data |
| `SPW`, `RPW` (stack depth bits) | `--spw N`, `--rpw N` | 5: 32 entries each |
| `MUL = 1` | `--mul` | off |
| `HAS_A = 0` | `--no-a` | on |
| `HAS_CARRY = 0` | `--no-carry` (then no 32-bit math) | on |

The compiler uses I/O reads and writes only where the program does. Set `IO_READ = 1` if it reads a port.

**Data RAM contents.** Initialized and zeroed variables are part of `prog.data.hex`, and there is no startup
code that sets them. After a reset without reconfiguring the FPGA they keep the values of the last run, so a program
that must survive a reset has to set its variables itself.

## Run C in RTL

Run these commands from the repository root with Icarus Verilog installed.
The [runner](../../tools/run_c.py) builds the compiler, compiles all input files
together and passes the memory images to the [Verilog SoC](../../examples/uart/miser16cpu_example.v).
It uses a fresh directory under `build/run_c/` for each run.

```sh
make run C=compiler/examples/demo.c
python3 tools/run_c.py --pw 10 --mul -O2 compiler/examples/printf.c
printf 'ABCdef' | python3 tools/run_c.py --input-file - fpga/machxo2/swapcase.c
python3 tools/run_c.py --help
```

For a project with several source files, use a command like
`python3 tools/run_c.py -I include -DDEBUG=1 main.c display.c`. The runner
sets `UART_WAITS` for [uart.h](../examples/uart.h) so a store waits for TX space.
It applies the seven hardware options in the table above to both the compiler
and the CPU. Both memories default to 512 words. Each stack defaults to 32 entries.

| Option | Effect |
|---|---|
| `--input 'Abc'` | Send the UTF-8 bytes of the text on RX, with no added newline |
| `--input-file FILE` | Supply raw bytes, or use `-` to read stdin through EOF before simulation |
| `--div N` | Set clocks per serial bit for both pins, from 4 to 65,535 (default 8) |
| `--trace-led` | Log every change to the 16 LED pins with its cycle number |
| `--limit N` | Fail if the program is still running after N clocks (default 1,000,000) |
| `--vcd` | Save a waveform in `build/run_c/` under the first source file's stem, such as `hello.vcd` |

The [testbench](../../tools/run_c_tb.sv) starts an 8N1 frame on RX only when the
CPU waits for a byte at `0xC003`. A read after the supplied input runs out
ends the simulation successfully and reports input exhaustion. A read without
either input option fails. Standard output carries the decoded TX bytes, including
NUL. Diagnostics and the final LED value go to standard error.

The compiler ends `main` with a jump to itself. The testbench treats any such
jump as a halt and prints the signed 16-bit value in `T`. A deliberate loop
that compiles to the same jump also stops the simulation. The clock count
includes I/O waits and the final jump. It excludes reset and the time to finish
sending the last byte after execution stops. The command exits successfully
for any value in `T`. Build errors and timeouts produce a nonzero exit status.

The simulation enables a 32-bit cycle counter. Reading `0xC010` returns the
low word and captures the high word for a subsequent read at `0xC011`.
The FPGA examples leave this optional counter disabled.

## Options

| Option | Effect |
|---|---|
| `-O0` | quick compile, no inlining, no loop optimization |
| `-O1` | default, also `-Os`: smallest code that is not slow. Repeated sequences become subroutines, except in loops |
| `--compact` | With `-O1`, share repeated sequences even inside loops. Fold read-only globals, constant arguments and unused returns when the compiler can see all uses. This can trade speed for a smaller program. |
| `--max-bytes N` | With `--compact --profile FILE`, spend spare instruction bytes on the most frequently executed shared code. The limit excludes data RAM. |
| `-O2` | fast code: more inlining, loops turned around, nothing shared. If the code then does not fit in `PW`, the parts that run least are shared until it does |
| `--beam N` | Search width of the code generator. The default is 24, or 64 with `--compact`. A wider search can take longer to compile. An explicit width overrides either default. |
| `-I DIR`, `-D NAME[=VALUE]` | as usual |
| `--run [N]` | run on the model, at most N cycles (default 100 million). Prints UART output, cycles and `T`, the return value of main |
| `-v` | words and stack items per function |
| `-fno-strict-aliasing`, `-fno-inline`, `-fno-loops`, `--no-outline` | switch one optimization off |
| `--byte-sizeof` | `char` holds 8 bits and `sizeof` counts bytes. One char still fills a word |

Several source files can be given; they are compiled as one program. Functions that main does not reach are dropped.

Every program is checked against the core's limits: code and data size, the depth of both hardware stacks, and the ISA's
rules on instruction pairs. The compiler reports what does not fit instead of writing a broken program. The one case it
cannot check is recursion, where it prints a warning.

## Ports

An address with bit 15 set is a port. Use `volatile`:

```c
#define LED       (*(volatile unsigned *)0xC000)
#define UART_DATA (*(volatile unsigned *)0xC001)
LED = 0x55;
```

Every access in the source happens exactly once and in order. Addresses from 0xC000 cost one instruction, 0x8000 to 0xBFFF
three. `examples/uart.h` has the ports of the example system.

## Examples

| Program | What it demonstrates |
|---|---|
| [hello.c](../examples/hello.c) | Printing a string on the UART |
| [primes.c](../examples/primes.c) | Finding primes with a sieve and printing them recursively |
| [demo.c](../examples/demo.c) | Strings, a 32-bit sum, sorting, CRC and a state machine in 512 words |
| [printf.c](../examples/printf.c) | Formatting 32-bit numbers with `printf` (use `--pw 10`) |

Run the demo on the built-in simulator.

```sh
./miser16cc examples/demo.c -o build/demo --run
```

```
Miser 16 CPU C demo
sum  0035758c
min  fc18
max  012c
crc  ac39
calc 0028
```

On hardware, the examples poll the UART status port by default. Enable `IO_READ` for polling.
If the UART drives `io_ready` and the CPU has `IO_WAIT = 1`, compile with `-DUART_WAITS` to omit the polling loop.

## Assembly functions

A function can be written in assembly as a whole. The arguments are on the data stack with the last one in T, the
function removes them and leaves its result. The words are those of `miser16asm.py`, labels are local, and `exit` may be
left out at the end.

```c
unsigned swapbytes(unsigned x) {
  asm("dup lit 255 and swap u2/ u2/ u2/ u2/ u2/ u2/ u2/ u2/ swap "
      "dup + dup + dup + dup + dup + dup + dup + dup + or exit");
}
```

A global variable's or function's name can follow `lit`. Such a function may change A and the carry, and has to leave the return stack
as it found it. Assembly inside a C function is not supported. `__attribute__((noinline))` keeps a function separate.

## Profiles

When a program is too large for `-O2` as a whole, a profile puts the speed where the time goes:

```
./miser16cc big.c -o big --pw 12 --aw 12 --run --write-profile big.profile
./miser16cc big.c -o big --pw 12 --aw 12 --profile big.profile --hot 0.02 --hot-opt 1
```

Functions with more than the share `--hot` of all cycles are built for speed (`--hot-opt 2`, or the milder 1), the others
for size, and the linker shares code in the least used places until the program fits.

### Profile-guided inlining with a code limit

For a compact build, first run a representative input on the simulator.
The profile records how often each instruction executed. Give the linker
a byte limit on the second pass. For example, a limit of 5,398 bytes
allows up to 2,699 instruction words.

```sh
./miser16cc big.c -O1 --compact --pw 12 --aw 12 -o train --run --write-profile big.prof
./miser16cc big.c -O1 --compact --pw 12 --aw 12 -o big --profile big.prof --max-bytes 5398
```

The linker starts with the same compact program. It ranks calls to
compiler-generated helpers by estimated cycles saved per extra word,
then puts the original instructions back at the busiest sites that fit.
Other callers continue sharing the helper. The hardware limit still applies,
and an odd byte left over cannot hold another instruction.

Keep the compiler and options the same for both passes. Initial data can
change if the instruction image stays identical. The compiler rejects a
stale instruction profile or a limit smaller than the compact image.
Changing the workload can change which call sites are worth expanding.
Measure the result on a separate input whenever possible.

## Writing small code

Try `-O1 --compact` and compare the code size and cycle count with `-O1`.
Compact builds can share loop bodies across functions, eliminate unused
arguments and combine consecutive word accesses. The compiler can also
replace switch branches with tables of constants in data RAM. Check
the reported data usage when RAM is tight.

After assigning RAM addresses, the linker can share instructions that
access different local variables at the same address in separate functions.
When two choices save the same number of words, it favors the one with
the lower estimated call overhead.

- Use `int` and `unsigned`. Each 32-bit operation costs two to four times as much.
- Pass at most three or four values, and keep few variables alive at once. Past that they move to memory, two words per access.
- `static` functions called once are inlined.
- Comparing with zero is cheapest. Unsigned and signed compares cost the same.
- Division and 16-bit multiplication are calls (about 36 and 20 words, once per program), and `*` with `--mul` is two words.
- printf costs about 450 words. The small print routines in `demo.c` cost about 60.
