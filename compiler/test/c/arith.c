#include "test.h"
#include <stdint.h>
#include <limits.h>

// The high words need three instructions to load. Exercise both states
// of carry and borrow, including a literal used by both halves.
static void wide_constants(void) {
  volatile uint32_t input = 0x0001fffful;
  check(input + 0x40000001ul == 0x40020000ul);
  check(input + 0x80008000ul == 0x80027ffful);
  check(input - 0xbfff0001ul == 0x4002fffeul);
  check(0x5fff0000ul - input == 0x5ffd0001ul);
  check(input + 0x9e370000ul == 0x9e38fffful);
}

int main(void) {
  wide_constants();
  volatile int a = -1234, b = 17; volatile unsigned ua = 50000u, ub = 300; volatile int32_t l = -123456789, k = 1000; volatile uint32_t ul = 4000000000u, uk = 70001u;
  check(a / b == -72); check(a % b == -10); check(ua / ub == 166); check(ua % ub == 200); check(a * b == -20978); check((unsigned)(ua * ub) == 57792u);
  check(a >> 3 == -155); check(ua >> 5 == 1562); check(b << 5 == 544); check((a ^ b) == -1217); check((a & 0xff) == 46); check((a | 1) == -1233); check(~b == -18); check(-a == 1234);
  check(l / k == -123456); check(l % k == -789); check(ul / uk == 57142); check(ul % uk == 2858u); check(l * k == 1097262584); check(ul * uk == 2197071872u);
  check(l >> 9 == -241127); check(ul >> 13 == 488281); check(l << 3 == -987654312); check((l & 0xffff) == 13035); check((uint32_t)l > ul); check(l < k); check(!(ul < uk)); check(l + ul != 0);
  check((int32_t)a * b == -20978L); check((uint32_t)ua * ub == 15000000ul); check((int32_t)a * a == 1522756L); check((unsigned)l == 13035u); check((int32_t)a == -1234L); check((uint32_t)ua == 50000ul);
  check(INT_MIN == -32768L); check(INT32_MIN < 0); check(a < b); check(ua > ub); check((unsigned)a > ub); check(a <= -1234); check(b >= 17);
  int c = b; c <<= 2; c -= 8; c /= 5; c |= 32; c ^= 3; c %= 40; check(c == 7); unsigned s = 0; check(b << s == 17); s = 15; check(ua >> s == 1); uint32_t w = 1; w <<= 31; check(w >> (s + 16) == 1);
  _Bool t = ub; check(t == 1); t = 0; check(!t); char ch = 200; check(ch == 200); check((a, b) == 17); check((a < 0) + (b < 0) == 1); check(a / -1 == 1234 && a / 1 == a && a % 2 == 0 && a / 16 == -77 && a % 16 == -2);
  return failures;
}
