#include "test.h"
#include <stddef.h>
struct P { int x, y; }; struct Q { struct P p[3]; long l; char c; union { int i; unsigned u[2]; long w; } v; };
struct B { unsigned a : 3; int b : 5; unsigned c : 8; unsigned d : 12; };
static struct Q q = {{{1, 2}, {3, 4}, {.y = 6, .x = 5}}, -70000L, 'q', {7}};
static int arr[] = {[4] = 9, [1] = 3, 4}; static const char *names[] = {"zero", "one", "two"}; static int m[3][4] = {{1, 2}, {3}, {4, 5, 6, 7}};
static int *ptr = &arr[2]; static char text[8] = "ab"; enum { A = 5, B, C = 1 << 4 }; int common; static int (*fp)(int);
static int twice(int x) { return x * 2; } static int inc(int x) { return x + 1; } static int (*const tab[])(int) = {twice, inc};
static struct P add(struct P a, struct P b) { a.x += b.x; a.y += b.y; return a; }
static struct Q pass(struct Q s) { s.l *= 2; s.p[1].x = 42; return s; }
static int counter(void) { static int n = 10; return n++; }
// These sibling functions can reuse a RAM slot. Shared code must still
// access the correct local on every call and preserve the distinct tails.
static __attribute__((noinline)) int first(int value) {
  volatile int local = value;
  return local + local + local + 1;
}
static __attribute__((noinline)) int second(int value) {
  volatile int local = value;
  return local + local + local + 2;
}
int main(void) {
  volatile int z = 0;
  check(first(4 + z) == 13);
  check(second(5 + z) == 17);
  check(first(2 + z) == 7);
  check(sizeof(int) == 1); check(sizeof(long) == 2); check(sizeof(struct P) == 2); check(sizeof(struct Q) == 11); check(sizeof(arr) == 5); check(offsetof(struct Q, l) == 6);
  check(q.p[2].x == 5 && q.p[2].y == 6 && q.l == -70000L && q.c == 'q' && q.v.i == 7); check(arr[z] == 0 && arr[1] == 3 && arr[2] == 4 && arr[3] == 0 && arr[4] == 9);
  check(names[1 + z][2] == 'e'); check(m[2][3 - z] == 7 && m[z][1] == 2 && m[1][1] == 0); check(*ptr == 4 && ptr[-1] == 3 && ptr - arr == 2); check(text[1] == 'b' && text[2] == 0 && text[7] == 0); check(A + B + C == 27); check(common == 0);
  struct P s = add((struct P){1, 2}, (struct P){10 + z, 20}); check(s.x == 11 && s.y == 22);
  struct Q t = pass(q); check(t.l == -140000L && t.p[1].x == 42 && q.p[1].x == 3 && t.v.i == 7);
  fp = tab[z]; check(fp(21) == 42); check(tab[1 + z](1) == 2); check(counter() + counter() + counter() == 33);
  struct B b = {5, -7, 200, 3000}; b.a += 4; b.b--; b.d ^= 1; check(b.a == 1); check(b.b == -8); check(b.c == 200); check(b.d == 3001);
  union { long l; unsigned w[2]; } u; u.l = 0x12345678; check(u.w[0] == 0x5678 && u.w[1] == 0x1234);
  int local[6] = {1, 2, 3}; int sum = 0; for (int *p = local; p < local + 6; p++) sum += *p; check(sum == 6);
  struct P *pp = &q.p[z]; pp++; pp->y = 99; check(q.p[1].y == 99); int k = 3; k += k++ * 0; check(k == 3 || k == 4);
  return failures;
}
