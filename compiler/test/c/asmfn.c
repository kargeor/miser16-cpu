#include "test.h"
// A function whose whole body is assembly: arguments are on the stack, the last one in T; leave the result in T.
static unsigned swapbytes(unsigned x) { asm("dup lit 255 and swap u2/ u2/ u2/ u2/ u2/ u2/ u2/ u2/ swap dup + dup + dup + dup + dup + dup + dup + dup + or exit"); }
volatile unsigned left_word = 11, right_word = 15;
// Moving the two matching tails must keep each read next to its load.
static unsigned read_one(unsigned choice) {
  asm("jz right lit left_word ld qr jmp done right: lit right_word ld qr done: dup + exit");
}
static unsigned detached(unsigned a) {
  asm("dup jz zero 2 + jmp twice zero: 3 + exit twice: 1 xor exit");
}
int main(void) {
  volatile unsigned v = 0x1234;
  check(swapbytes(v) == 0x3412);
  check(read_one(0) == 30 && read_one(1) == 22);
  check(detached(0) == 3 && detached(3) == 4);
  return failures;
}
