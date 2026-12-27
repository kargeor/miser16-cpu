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

## Options

| Option | Effect |
|---|---|
| `-O0` | quick compile, no inlining, no loop optimization |
| `-O1` | default, also `-Os`: smallest code that is not slow. Repeated sequences become subroutines, except in loops |
| `--compact` | with `-O1`: share sequences in loops too. Smallest and slower |
| `-O2` | fast code: more inlining, loops turned around, nothing shared. If the code then does not fit in `PW`, the parts that run least are shared until it does |
| `--beam N` | search width of the code generator, default 24. `--beam 60` takes about twice as long and saves around half a percent; 8 to 16 is quicker |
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

## Writing small code

- Use `int` and `unsigned`. Each 32-bit operation costs two to four times as much.
- Pass at most three or four values, and keep few variables alive at once. Past that they move to memory, two words per access.
- `static` functions called once are inlined.
- Comparing with zero is cheapest. Unsigned and signed compares cost the same.
- Division and 16-bit multiplication are calls (about 36 and 20 words, once per program), and `*` with `--mul` is two words.
- printf costs about 450 words. The small print routines in `demo.c` cost about 60.
