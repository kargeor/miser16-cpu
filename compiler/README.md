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

| Output | Contents |
|---|---|
| `build/hello.hex` | Instructions, one 16-bit word per line |
| `build/hello.data.hex` | Initial contents of data RAM |
| `build/hello.lst` | Instructions, labels and variable addresses |

The default configuration has room for 512 instructions and 448 data words after reserving
space for both stacks. Use `--pw` and `--aw` to match the memory sizes in your design.
See the [user guide](docs/user-guide.md) for optimization options, I/O, profiling and inline assembly restrictions.

## Where the C front end comes from

The first build downloads [widcc at revision `3d8385c`](https://github.com/fuhsnn/widcc/tree/3d8385c5841ed32a17f7d6b846ebcf7d1d958404).
The [fetch script](tools/fetch_frontend.py) checks the SHA-256 digest of each of seven C files,
one header and the license. It then applies the [Miser 16 port](tools/widcc_port.py) for
word addressing, 16-bit integers and pointers, and volatile I/O.

The generated files stay in the Git-ignored `fe/` directory. Each build verifies them before
compiling. A complete, verified copy works offline, including after `make clean`. If the check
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

The [feature tests](test/c) run six C programs under seven compiler configurations.
They cover control flow, data layout, arithmetic, library calls, assembly functions and volatile accesses.

## Licensing

The Miser-specific [compiler back end](src), runtime, port and build scripts use the
[project MIT license](../LICENSE). The compiled `miser16cc` executable also contains the adapted
widcc front end, based on chibicc, copyright 2019 Rui Ueyama and 2023 Hsiang-Ying Fu.
The build preserves the [upstream MIT notice](https://github.com/fuhsnn/widcc/blob/3d8385c5841ed32a17f7d6b846ebcf7d1d958404/LICENSE)
in `fe/LICENSE-widcc`. Include both notices when distributing the compiler binary.
