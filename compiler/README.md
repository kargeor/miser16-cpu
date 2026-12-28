# miser16cc

Compile a [freestanding subset of C11](docs/language.md) for [Miser 16 CPU ISA 1.0](../docs/ISA.md).
The compiler generates code and data images for the FPGA and includes a simulator so you can
run a program before connecting hardware.

## Build and run

From the repository root, use GNU Make, Python 3.9 or newer, a C11 compiler and a C++17 compiler.

```sh
cd compiler
make -j4
./miser16cc examples/hello.c -o build/hello --run
```

The [hello program](examples/hello.c) writes `Hello from C` to the simulated UART.
The last line reports the cycle count and the return value of `main` in `T`.

To run your C file on the Verilog CPU with Icarus, use `make run C=my.c` from
the repository root. See the [RTL quick start](../README.md#run-c-in-rtl) and
[runner options](docs/user-guide.md#run-c-in-rtl).

| Output | Contents |
|---|---|
| `build/hello.hex` | Instructions, one 16-bit word per line |
| `build/hello.data.hex` | Initial contents of data RAM |
| `build/hello.lst` | Instructions, labels and variable addresses |

The default configuration has room for 512 instructions and 448 data words after reserving
space for both stacks. Use `--pw` and `--aw` to match the memory sizes in your design.
See the [user guide](docs/user-guide.md) for optimization options, I/O, profiling and inline assembly restrictions.

## Where the C front end comes from

miser16cc uses [widcc](https://github.com/fuhsnn/widcc/tree/3d8385c5841ed32a17f7d6b846ebcf7d1d958404),
a descendant of [chibicc](https://github.com/rui314/chibicc), to preprocess, parse and type-check C.
The [Miser back end](src) takes the resulting syntax tree, optimizes the program and generates
Miser 16 instructions. The [target headers and runtime](src/lib.cpp) also live in this repository.

The repository contains the [fetch script](tools/fetch_frontend.py) and the
[Miser port](tools/widcc_port.py). The upstream sources stay out of Git.
On the first build, the script downloads widcc revision `3d8385c`, verifies each input with
SHA-256 and writes the following files to `fe/`.

| How the build uses widcc | Files |
|---|---|
| Copies unchanged | `hashmap.c`, `strings.c`, `unicode.c` |
| Adapts for word addressing, 16-bit integers and pointers, and volatile I/O | `parse.c`, `preprocess.c`, `tokenize.c`, `type.c`, `widcc.h` |
| Preserves the full MIT notice | `LICENSE` becomes `LICENSE-widcc` |

Each build verifies the files in `fe/` before compiling.
A complete, verified copy works offline, including after `make clean`. If the check
fails, move `fe/` aside to preserve any edits and run `make` again.

For an offline first build, download the [pinned source archive](https://codeload.github.com/fuhsnn/widcc/tar.gz/3d8385c5841ed32a17f7d6b846ebcf7d1d958404)
on a connected machine and pass its local path from the `compiler/` directory.

```sh
make -j4 WIDCC_ARCHIVE=/path/to/widcc.tar.gz
```

## Examples and tests

```sh
./miser16cc examples/primes.c -o build/primes --run
./miser16cc examples/demo.c -o build/demo --run
./miser16cc examples/printf.c --pw 10 -o build/printf --run
make test
```

The [feature tests](test/c) run seven C programs under eight compiler configurations.
They cover control flow, data layout, arithmetic, library calls, assembly functions, volatile accesses and compact code generation.

## Licensing and redistribution

The Miser-specific code uses the [project MIT license](../LICENSE). The `miser16cc` executable
links in the adapted widcc front end. The [widcc license](https://github.com/fuhsnn/widcc/blob/3d8385c5841ed32a17f7d6b846ebcf7d1d958404/LICENSE)
uses the same MIT terms with these copyright notices.

> Copyright (c) 2019 Rui Ueyama<br>
> Copyright (c) 2023 Hsiang-Ying Fu

When distributing the compiler binary, include both `../LICENSE` and `fe/LICENSE-widcc`
in the package. Keep `LICENSE-widcc` with any copies of the front-end sources.

Upstream [`unicode.c`](https://github.com/fuhsnn/widcc/blob/3d8385c5841ed32a17f7d6b846ebcf7d1d958404/unicode.c)
uses [Unicode 15.1 identifier tables](https://www.unicode.org/Public/15.1.0/ucd/DerivedCoreProperties.txt)
and credits Markus Kuhn’s [`wcwidth.c`](https://www.cl.cam.ac.uk/~mgk25/ucs/wcwidth.c)
for character widths. When packaging the front end or compiler, include the
[Unicode copyright and permission notice](https://www.unicode.org/license.txt) and retain that credit.
