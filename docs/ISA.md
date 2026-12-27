# Miser 16 CPU instruction set, version 1.0

ISA 1.0 is frozen. A program written for ISA 1.x runs unchanged on every later 1.y core with the same options.
A 1.y release may only give meaning to encodings that are reserved here. Anything else needs ISA 2.0.

## 1. Machine state

| State | Width | Reset value | Notes |
|---|---|---|---|
| T | 16 | undefined | Top of the data stack. The only datapath register. |
| PC | PW bits (default 9) | 0 | Address of the current instruction. |
| sp | SPW bits (default 5) | 0 | Data stack pointer. |
| rsp | RPW bits (default 5) | 0 | Return stack pointer. |
| A | AW bits (default 9) | undefined | Address register. Option HAS_A. |
| C | 1 | undefined | Carry flag. Option HAS_CARRY. |
| Q | 16 | see 1.3 | The word that the data RAM's second port returns this cycle. Not a register a program can name. |

Code memory: 2^PW words of 16 bits, read only by the core. Data memory: 2^AW words of 16 bits.
PW may be 9 to 12 and AW 9 to 16. AW must be greater than both SPW and RPW, and AW >= max(SPW, RPW) + 2
is required so that the two stacks and a data area all fit (see 1.2).

### 1.1 The stacks

Both stacks live in data memory. They are circular: pushing past the last slot or popping past the first
wraps the pointer modulo 2^SPW (or 2^RPW). Wrapping is defined behavior; it overwrites the oldest entries.

- Data stack slot k is data address DS(k) = 2^AW - 2^SPW + k (the top 2^SPW words of data memory).
  NOS, the second item of the data stack, is the word at DS(sp). T is not stored in memory.
- Return stack slot k is data address RS(k) = k (the bottom 2^RPW words). R, the top of the return stack, is
  the word at RS(rsp).
- A push writes the new entry at slot pointer+1 and then increments the pointer. A pop decrements it.

### 1.2 Memory map (data addresses)

| Address | Use |
|---|---|
| 0 to 2^RPW - 1 | Return stack (32 words by default) |
| 2^RPW to 2^AW - 2^SPW - 1 | Data, free for programs (0x020 to 0x1DF by default: 448 words) |
| 2^AW - 2^SPW to 2^AW - 1 | Data stack (0x1E0 to 0x1FF by default) |
| 0x8000 to 0xFFFF | I/O, when IO_READ or IO_WRITE is on (section 6) |

Loads and stores to the two stack areas are reserved: the result is undefined. (The core would read or write
the same RAM word through both ports in one cycle, which Cyclone V and Artix-7 block RAMs leave undefined.)
A data address is always taken modulo 2^AW below 0x8000.

### 1.3 Q, the second port's word

Every instruction can read Q. Q is:

- the word read by the previous instruction if that instruction was a load issue (ld, lda);
- the product half if the previous instruction was a multiply issue (mul, mulh);
- io_rdata if the previous instruction was a load issue from an I/O address (IO_READ on);
- otherwise R, the top of the return stack.

After reset the first instruction sees Q, R and NOS as undefined. The stacks start empty (sp = rsp = 0).

## 2. Instruction formats

Every instruction is one 16-bit word and takes one clock cycle (plus I/O wait states, section 6.3).

| Bits 15 14 | Format |
|---|---|
| 1 x | Literal |
| 0 0 | Branch |
| 0 1 | ALU |

### 2.1 Literal: `1iii iiii iiii iiii`

Push the 15-bit immediate, sign-extended to 16 bits: ( -- n ). One instruction reaches 0x0000 to 0x3FFF and
0xC000 to 0xFFFF (-16384 to 16383). The old T becomes NOS.

### 2.2 Branch: `00bb tttt tttt tttt`

| bb | Name | Effect |
|---|---|---|
| 00 | jmp t | PC = t |
| 01 | jz t | ( x -- ): pop; if x was 0, PC = t, else PC + 1 |
| 10 | call t | Push the return address onto the return stack; PC = t. Its low PW bits are PC + 1 (mod 2^PW); its upper bits are undefined |
| 11 | jna t | If A != R (compared on the low AW bits), PC = t. No stack change. Needs HAS_A |

Targets are 12 bits, so 4096 instructions is the architectural limit. A target must be below 2^PW; the
upper bits are ignored by a core with a smaller PW. PC + 1 wraps modulo 2^PW. Execution past the last
instruction is undefined.

### 2.3 ALU: `01 z ss lll r dd S L P N a`

| Field | Bits | Meaning |
|---|---|---|
| z | 13 | Reserved. Must be 0. Encodings with z = 1 are reserved for later versions. |
| ss | 12-11 | Source of the new T: 00 logic, 01 add, 10 shift right, 11 compare |
| lll | 10-8 | Function, by ss (table 2.4) |
| r | 7 | Return: PC = R mod 2^PW (the low PW bits of R) and the return stack pops, in the same instruction |
| dd | 6-5 | Data stack: 00 none, 01 push (old T becomes NOS), 10 write the old T over NOS, 11 pop |
| S L | 4-3 | Memory: 00 none, 10 store, 01 load issue, 11 A or multiply (table 2.5) |
| P | 2 | Pop the return stack (with S L = 11: see table 2.5) |
| N | 1 | Push NOS onto the return stack |
| a | 0 | Address mode (table 2.5) |

All operands are read at the start of the cycle and all results written at the end: the new T, the stack
changes, the memory write and the new PC happen together. N, Q and R are the values at the start.

### 2.4 Functions (lll)

| ss | lll | New T | Notes |
|---|---|---|---|
| 00 | 000 | T | |
| 00 | 001 | N | |
| 00 | 010 | Q | |
| 00 | 011 | N and T | |
| 00 | 100 | N or T | |
| 00 | 101 | N xor T | |
| 00 | 110 | not T | |
| 00 | 111 | 0 | |
| 01 | 000 | N + T | C = carry out |
| 01 | 001 | N - T | C = carry out of N + not T + 1 (1 means no borrow) |
| 01 | 010 | N + T + C | C = carry out. Needs HAS_CARRY |
| 01 | 011 | N - T - (1 - C) | C = carry out of N + not T + C. Needs HAS_CARRY |
| 10 | 000 | T >> 1, logical | |
| 10 | 001 | T >> 1, arithmetic | |
| 11 | 001 | 1 if N < T signed, else 0 | |
| 11 | 011 | 1 if N < T unsigned, else 0 | |
| 11 | 101 | 1 if T = 0, else 0 | |
| 11 | 111 | 1 if T != 0, else 0 | |

Every other (ss, lll) pair is reserved. Only the add functions change C. With HAS_CARRY off, C does not exist.

### 2.5 Memory field (S L) and its legal companions

| S L | a | P | Operation | Legal values of the other fields |
|---|---|---|---|---|
| 00 | 0 | any | none | Any function; any dd; at most one of r, P, N |
| 10 | 0 | any | store: mem[T] = NOS | Any function except Q (ss lll = 00 010); any dd; r = 0; N = 0 |
| 01 | 0 | any | load issue from address T | ss lll = 00 000 (T unchanged); any dd; r = 0; N = 0 |
| 01 | 1 | any | load issue from address A, then A = A + 1 (mod 2^AW). Needs HAS_A | Any function; any dd; r = 0; N = 0 |
| 11 | 0 | 0 | a!: A = T (the old T). Needs HAS_A | Any function; any dd; at most one of r, N |
| 11 | 0 | 1 | Reserved (kept for a later way to save A) | |
| 11 | 1 | 0 / 1 | Multiply issue: low half (P = 0) or unsigned high half (P = 1) of T x N. Needs MUL. P does not pop | Any function; any dd; r = 0; N may be set |

The store writes the NOS of the start of the cycle. A store may not read Q, because an I/O store held by wait
states sees its own address's RAM word on port 2 instead of R. A load or multiply issue does not change T itself unless
its function does (only lda may carry a function); its result arrives as Q in the next instruction.
Everything not listed is reserved, including S L = 00 with a = 1 and S L = 10 with a = 1.

### 2.6 Hazards (the one rule)

The instruction right after a **store**, a **load issue** or a **multiply issue** sees Q from that
instruction instead of R:

- After a store it must not read Q, return (r = 1) or execute jna. (Q there is undefined.)
- After a load or multiply issue it may read Q (that is how the result is used), but must not return or
  execute jna, because those need R.

Because none of those three can carry r = 1, the next instruction is always the one at PC + 1, so the rule is
checked on adjacent instructions only. Stack changes by P and N in the next instruction are fine.

## 3. Assembler words

| Word | Effect | Encoding | Notes |
|---|---|---|---|
| nop | ( -- ) | 4000 | |
| dup | ( a -- a a ) | 4020 | |
| over | ( a b -- a b a ) | 4120 | |
| swap | ( a b -- b a ) | 4140 | |
| drop | ( a -- ) | 4160 | |
| nip | ( a b -- b ) | 4060 | |
| + / - | ( a b -- a+b ) / ( a b -- a-b ), set C | 4860 / 4960 | |
| +c / -c | with carry / borrow, set C | 4A60 / 4B60 | HAS_CARRY |
| and / or / xor | ( a b -- a op b ) | 4360 / 4460 / 4560 | |
| invert | ( a -- not a ) | 4600 | |
| u2/ / 2/ | ( a -- a>>1 ) logical / arithmetic | 5000 / 5100 | |
| < / u< | ( a b -- flag ) signed / unsigned | 5960 / 5B60 | |
| 0= / 0<> | ( a -- flag ) | 5D00 / 5F00 | |
| ld | ( addr -- addr ), issue a load | 4008 | the next word reads Q |
| lda | ( -- ), issue a load from A, A + 1 | 4009 | HAS_A |
| qr | ( x -- q ) | 4200 | T = Q |
| q | ( -- q ) | 4220 | same encoding as r@ |
| @ | ( addr -- x ) | 4008 4200 | macro: ld qr |
| @+ | ( -- x ), A + 1 | 4009 4220 | macro: lda q. HAS_A |
| ! | ( x addr -- x ), mem[addr] = x | 4170 | |
| !a | ( x addr -- addr ) | 4070 | |
| a! | ( addr -- ), A = addr | 4178 | HAS_A |
| mul / mulh | ( a b -- a b ), issue | 4019 / 401D | MUL |
| * / *h | ( a b -- lo ) / ( a b -- hi ) | 4019 4260 / 401D 4260 | macros. MUL |
| r@ | ( -- r ) | 4220 | |
| r> | ( -- r ), R pops | 4224 | |
| n>r | ( a b -- b ), R: ( -- a ) | 4062 | |
| rdrop | R pops | 4004 | |
| exit | return | 4080 | |
| word.ret | fold a return into a one-word ALU word | +0080 | not on ld, lda, mul, mulh, !, !a, r>, rdrop, n>r or macros |

Literals: `lit n` or a bare number. A value from 0x4000 to 0xBFFF does not fit one literal. The assembler
builds 0x6000 to 0x7FFF as `lit, u2/` (2 words) and every other such value as `lit, lit, +` (3 words), which
sets C. Data: `.org n` and `.word n` fill the data image.

Idioms: shift left is `dup +`. Branch if not zero is `0= jz`. With MUL, `lit 256 *h` is x >> 8 and
`lit 256 *` is x << 8. A full product ( a b -- lo hi ) is `over over * swap n>r *h r> swap` (10 cycles).

## 4. Options and reserved encodings

| Option | Off means | Encodings that become reserved |
|---|---|---|
| HAS_A | no A | jna, lda (and @+), a! |
| HAS_CARRY | no C | add functions 010 and 011 (+c, -c) |
| IO_WRITE | stores never reach I/O | stores to addresses 0x8000 to 0xFFFF |
| IO_READ | loads never reach I/O | load issues from addresses 0x8000 to 0xFFFF |
| IO_WAIT | io_ready is ignored | none |
| MUL | no multiplier | multiply issue (mul, mulh) |

A reserved encoding does something on a core without the option (for example mul acts as a! there) but
programs must not rely on it. The assembler refuses reserved encodings for the options it is given. It
cannot see addresses computed at run time, so I/O addresses are the programmer's responsibility.

## 5. Calling convention

- Arguments and results go on the data stack; the callee consumes its arguments.
- The return stack is balanced across a call: whatever a routine pushes with n>r it pops before exit.
- A and C are caller-saved scratch. A routine may change them, and a caller that needs A after a call sets it
  again. There is no instruction to read A.
- The data stack holds 32 entries and the return stack 32 (one taken per call level); deeper use wraps.

## 6. I/O

### 6.1 Addresses

An address with bit 15 set is I/O when the matching option is on; io_addr carries the low 15 bits. A single
literal reaches 0xC000 to 0xFFFF. Loads through A (lda) never reach I/O.

### 6.2 Timing

- Write (IO_WRITE): during the store, io_we is high with io_addr = T[14:0] and io_wdata = NOS. RAM is not written.
- Read (IO_READ): ld from an I/O address issues the read. During the next instruction io_re is high, io_addr
  is still T[14:0] (ld keeps T), and that instruction gets io_rdata as Q. The read happens even if that
  instruction ignores Q.

### 6.3 Wait states (IO_WAIT)

While io_we or io_re is high and io_ready is low, the core freezes: no register, flag, stack, memory or PC
change, and the same access is presented again in the next cycle. A device acts when io_ready is high
together with io_we or io_re.

## 7. Reset

Hold rst high for at least one cycle. Afterwards PC = sp = rsp = 0 and execution starts at address 0. T, A, C,
NOS, R and Q are undefined until written. Memory keeps its contents. No memory or I/O write happens while rst
is high.

## 8. Reserved space for later versions

- ALU bit 13 (z = 1): 8,192 encodings.
- S L = 11, a = 0, P = 1: kept for a way to save A.
- Function codes: add 100 to 111, shift 010 to 111, compare 000, 010, 100 and 110.
- The field combinations section 2.5 doesn't list (for example return together with an R pop or push).

## 9. Considered for 1.0 and declined

Costs are Yosys Artix-7 LUTs against the 137-LUT default core.

| Addition | Cost | What it would save | Decision |
|---|---|---|---|
| a@, read A | 18 LUTs (measured) | Saving A around a call inside an A loop: about 4 words per call site | Declined: A is caller-saved |
| Store A to memory | 8 LUTs (measured) | Same, through a memory word | Declined |
| Clean return address (upper bits 0) | 6 LUTs (measured) | Only code that inspects return addresses | Declined: upper bits undefined |
| One-word shift left | about 16 LUTs (estimate: a fifth input to every per-bit final mux) | 1 word and 1 cycle per shift (dup + today) | Declined |
| Branch if not zero, branch on carry | needs a fifth branch code; all four are used | 1 word and 1 cycle (0= jz today) | Declined |
| Interrupts | about 25 to 40 LUTs (estimate) | Polling loops | Declined for 1.0; bit 13 keeps room |
| Byte access or byte swap | about 16 LUTs (estimate) | High byte: 3 cycles with MUL (lit 256 *h), 8 without | Declined |
| One-literal constants 0x4000 to 0xBFFF | no free input in the per-bit LUTs | 1 or 2 words per such constant | Declined: the assembler expands them |
