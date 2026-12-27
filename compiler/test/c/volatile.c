#include "test.h"
// Each access to a volatile object happens exactly once and in order: the port 0xC010/11 is the test bench's cycle counter.
#define LO (*(volatile unsigned *)0xC010)
int main(void) { unsigned a = LO, b = LO; check(b != a); check(b - a < 60); UART = 'a'; UART = 'b'; UART = 'b'; volatile int k = 5; k; k++; check(k == 6); return failures; }
