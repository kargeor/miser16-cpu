#include "test.h"
// A function whose whole body is assembly: arguments are on the stack, the last one in T; leave the result in T.
static unsigned swapbytes(unsigned x) { asm("dup lit 255 and swap u2/ u2/ u2/ u2/ u2/ u2/ u2/ u2/ swap dup + dup + dup + dup + dup + dup + dup + dup + or exit"); }
int main(void) { volatile unsigned v = 0x1234; check(swapbytes(v) == 0x3412); return failures; }
