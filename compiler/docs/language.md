# Supported C, memory model and library

The compiler supports a freestanding subset of C11. The CPU addresses memory in 16-bit words, and
**a char fills a whole word**. By default `CHAR_BIT` is 16. Check code that assumes 8-bit bytes.

## Types

| Type | Bits | `sizeof` | Notes |
|---|---|---|---|
| `_Bool` | 1 used | 1 | |
| `char` | 16 | 1 | signed; `unsigned char` holds 0 to 65535. `& 0xff` where a program relies on 8 bits |
| `short`, `int`, enums | 16 | 1 | |
| `long` | 32 | 2 | low word at the lower address |
| pointers | 16 | 1 | a word address; function pointers are code addresses |
| `long long`, `float`, `double`, `_Complex`, `_BitInt`, `_Atomic` | | | refused |

`stdint.h` has the 16 and 32-bit types and the `least` and `fast` types. `int8_t` and `uint8_t` do not exist, because no type has
8 bits. An `int` constant above 32767 has type `long`, so `-32768` is a long too: write `-32767 - 1` or `INT_MIN`.

With `--byte-sizeof` a `char` behaves as 8 bits (values are cut to 8 bits, `uint8_t` exists) and `sizeof` gives 1 for char and 2 for
int. One char still fills a word of memory, so buffers take twice the room they would on a byte machine, and a program
that looks at the bytes of an int through a `char *` does not work.

Structs have no padding: every member starts on the next word. Bit-fields of `int` and `unsigned` share words from the low bit
up. Struct assignment, struct arguments and struct results work.

## Not supported

The compiler stops with a message at the source line for each of these:

- floating point, `long long`, `_Complex`, `_Atomic`, `_Thread_local`
- variable-length arrays and `alloca`
- labels as values (`&&label`, `goto *p`)
- bit-fields of `long`
- wide string literals
- `asm` inside a function (a whole function in `asm` works, see the user guide)
- `_Generic`
- a program that uses 32-bit math or division for a core without carry (`--no-carry`)

There is no separate linking: give all C files on one command line. `typeof` is spelled `__typeof__`. Statement expressions, designated
initializers, compound literals, `_Static_assert`, `__builtin_expect` and `__builtin_offsetof` work.
`__attribute__((noinline))` is used, other attributes are ignored.

Signed overflow wraps. A right shift of a negative number is arithmetic. A shift by the width or more, and a division by zero,
give an unspecified value. By default two pointers to different types (16-bit integer, 32-bit integer, pointer) are assumed not to
point at the same object, as the C standard allows; `-fno-strict-aliasing` turns that off. Unions work either way.

## Memory

One data RAM of 2^AW words holds everything but the code:

```
0x0000 .. 0x001f   return stack (2^RPW words, managed by the core)
0x0020 ..          globals, static variables, constants and strings
                   memory variables of functions (static frames, shared by functions that are never active together)
                   software stack, only if a recursive function has arrays or variables in memory
.. 2^AW - 33       free
2^AW - 32 ..       data stack (2^SPW words, managed by the core)
0x8000 .. 0xffff   ports
```

- The default core has 512 - 64 = 448 words for data. `const` data and strings use them too: there is no way to read the code RAM.
- Most locals live on the two hardware stacks. Arrays, structs, variables whose address is taken and what does not fit on
  the stacks get a fixed place in RAM (the listing shows them), so they cost no setup when a function is called.
- `NULL` is address 0, a word of the return stack, so a write through a null pointer damages the program.
- Uninitialized globals are zero in `prog.data.hex`. See the user guide about resets.

### Stack limits

Both hardware stacks hold 32 words, one of the data stack's in T. Nothing in the hardware reports an overflow. The compiler adds up the
deepest call chain, including the subroutines that the linker creates, prints it (`stacks: data 9, return 6 of 32`), and if
it is over the limit compiles the functions on that chain again with less room. If that is not enough it stops with an error.

It cannot know the depth of recursion. For a recursive program it prints a warning and shows the depth of one pass with a `+`.
A small recursive function uses 1 to 3 words of each stack per level, so about 8 to 15 levels are safe. Function pointers are
followed to every function whose address is taken.

## Volatile and ports

- Each read and write of a `volatile` object in the source is done exactly once, in source order.
- The order relative to other variables is not fixed.
- A `volatile long` is two accesses, low word first.
- Ports are the addresses from 0x8000. Loads through the A register never reach them, and the compiler uses A only for
  loads that are not volatile, so **every access to a port has to be volatile**.
- There are no interrupts in ISA 1.0.

## Calls

Arguments go on the data stack from left to right, so the last one is in T; a `long` is pushed low word first. The callee removes
them. A result is left in T, a `long` with the high word in T. Structs are passed as a pointer to a copy, and returned through a hidden first
argument. The variable arguments of `f(x, ...)` are in a buffer in memory whose address is the last argument. A and the carry
are not preserved.

`main` starts at address 0 with empty stacks. When it returns, the core stays in a jump to itself with the
result in T.

## Library

Only what a program uses is linked.

| Header | Contents |
|---|---|
| `string.h` | memcpy, memmove, memset, memcmp, strlen, strcmp, strncmp, strcpy, strcat, strchr. Sizes count words |
| `stdlib.h` | abs, labs, rand, srand |
| `stdio.h` | puts, printf with `%d %i %u %x %c %s %%` and `%ld %li %lu %lx`, without widths. They call `putchar`, **which your program defines** |
| `stdarg.h`, `stddef.h`, `stdint.h`, `stdbool.h`, `limits.h` | the usual |

There is no malloc, and there are no files. The helpers for multiplication, division, variable shifts, 32-bit
compares and struct copies come in the same way; their names start with two underscores.

| Operation, operands in memory | Cycles, about | With MUL |
|---|---|---|
| 16-bit add, and, compare | 1 to 3 (operands on the stack) | |
| 32-bit add, subtract | 5 to 8 (operands on the stack) | |
| 16 x 16 multiply | 140 | 5 |
| 32 x 32 multiply | 600 | 39 |
| 16 / 16 divide | 400 | 400 |
| 32 / 32 divide or remainder | 2,200 | 2,300 |
