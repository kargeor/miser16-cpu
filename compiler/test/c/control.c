#include "test.h"
static volatile unsigned ticks, sample;
static int untouched = 7, mutable = 11;
static int *const alias = &mutable;
static __attribute__((noinline)) int update(int *total, int factor, int value) {
  *total += factor * value;
  return *total + 1;
}
static __attribute__((noinline)) int read_mutable(void) { return mutable; }
static void arguments(void) {
  int total = 0;
  // Two arguments are fixed and both results are discarded. The stores
  // through the caller's frame address must survive specialization.
  update(&total, 3, 4);
  update(&total, 3, 5);
  check(total == 27 && untouched == 7);
  check(read_mutable() == 11);
  *alias = 19;
  check(read_mutable() == 19);
}

static void scaled_loop(void) {
  unsigned index = 0;
  do {
    sample = index << 15;
    ++ticks;
  } while (++index != 3);
  check(ticks == 3);
}
static int sw(int x) { switch (x) { case 0: return 10; case 1: case 2: return 20; case 5: x++; case 6: return x; case -3: return 1; case 0x7fff: return 2; default: return -1; } }
static int dense(unsigned x) { int r = 0; switch (x) { case 0: r = 5; break; case 1: r = 9; break; case 2: r = 14; break; case 3: r = 1; break; case 4: r = 77; break; case 5: r = 3; break; case 6: r = 8; break; case 7: r = 6; } return r; }
static int loops(int n) { int s = 0; for (int i = 0; i < n; i++) { if (i == 3) continue; if (i == 8) break; int j = i; while (j--) { if (j == 2) goto next; s += j; } next: s++; } do s += 2; while (--n > 0); return s; }
static int logic(int a, int b) { return (a && b) + 2 * (a || b) + 4 * !a + (a ? b ? 8 : 16 : 32); }
static int gcd(int a, int b) { while (b) { int t = a % b; a = b; b = t; } return a; }
static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static int even(int n); static int odd(int n) { return n ? even(n - 1) : 0; } static int even(int n) { return n ? odd(n - 1) : 1; }
int main(void) {
  arguments();
  scaled_loop();
  volatile int z = 0;
  check(sw(0 + z) == 10); check(sw(1 + z) == 20); check(sw(2 + z) == 20); check(sw(5 + z) == 6); check(sw(6 + z) == 6); check(sw(-3 + z) == 1); check(sw(0x7fff - z) == 2); check(sw(99 + z) == -1);
  static const int want[] = {5, 9, 14, 1, 77, 3, 8, 6, 0}; for (unsigned i = 0; i < 9; i++) check(dense(i + z) == want[i]);
  check(loops(10 + z) == 68); check(logic(z, 1) == 38); check(logic(1, z) == 18); check(logic(z + 3, 4) == 11);
  check(gcd(1071 + z, 462) == 21); check(fib(13 + z) == 233); check(even(10 + z) == 1); check(odd(10 + z) == 0);
  return failures;
}
