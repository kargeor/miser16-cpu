#pragma once
#include <string>
// Runtime library, first part: assembler routines. Only what is used gets linked.
struct AsmLib { const char *name; int np, nr; const char *text; bool pure; };
static const AsmLib asmlib[] = {
  {"__icall", 1, 0, "dup drop.r drop.ret", false},                                 // jump to the address on top; drop.r also pushes it on R
  {"__sext", 1, 1, "lit 0 < 0= lit -1 +.ret", true},
  {"__shl", 2, 1, "l: dup jz z lit -1 + swap dup + swap jmp l z: drop.ret", true},
  {"__shr", 2, 1, "l: dup jz z lit -1 + swap u2/ swap jmp l z: drop.ret", true},
  {"__sar", 2, 1, "l: dup jz z lit -1 + swap 2/ swap jmp l z: drop.ret", true},
  // Keep the multiplier on R and (multiplicand, sum) on D. +keep preserves the multiplicand.
  {"__mul", 2, 1, "lit 0 n>r l: r@ 1 and jz s +keep s: swap dup + swap r> u2/ dup jz z swap n>r jmp l z: drop nip.ret", true},
  // ( n d -- r q ): 16 steps by falling through nested calls; r + bit is compared with d - r, so nothing overflows
  {"__udivmod", 2, 2, "lit __d ! drop lit 0 swap call a a: call b b: call c c: call e "
                      "e: dup + swap dup lit 0 +c n>r lit __d ld qr r@ - over over u< jz g drop r> + swap.ret "
                      "g: - rdrop swap lit 1 +.ret", true},
  {"__udiv", 2, 1, "call __udivmod nip.ret", true},
  {"__umod", 2, 1, "call __udivmod drop.ret", true},
  {"__ltu32", 4, 1, "swap n>r n>r - r> r> -c dup -c 0<>.pop.ret", true},
  {"__lts32", 4, 1, "n>r over over xor jz e < nip.p exit e: drop drop r> u<.ret", true},
  // A nonvolatile increment touches the high word only if the low word wraps.
  {"__inc32", 1, 0, "dupload q 1 + swap ! jz carry drop.ret carry: 1 + ld q 1 + swap ! drop exit", false},
  // (address -- low high) and (high low address --), in ascending address order.
  {"__readpair", 1, 2, "ld q swap 1 + @ exit", false},
  {"__writepair", 3, 0, "!a 1 + ! drop exit", false},
  {"__copy", 3, 0, "over + swap a! swap n>r l: lda q swap !a lit 1 + jna l rdrop drop.ret", false},
  {nullptr, 0, 0, nullptr, false}
};
// Second part: C, compiled like user code when it is needed.
extern const char *clib_source;
struct Header { const char *name; const char *text; };
extern const Header headers[];
