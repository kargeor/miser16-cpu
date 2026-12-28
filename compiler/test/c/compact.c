#include "test.h"

static volatile unsigned input, mark;
static unsigned words[4];
static unsigned long counter;

static __attribute__((noinline)) void put(unsigned *p, unsigned low, unsigned high) {
  p[0] = low;
  p[1] = high;
}

static __attribute__((noinline)) unsigned long read_pair(unsigned *p) {
  unsigned lo = p[0], hi = p[1];
  return ((unsigned long)hi << 16) | lo;
}

static void copy_pair(unsigned *p, unsigned *q) {
  p[0] = q[0];
  p[1] = q[1];
}

static __attribute__((noinline)) void increment(unsigned long *p, int overwrite) {
  unsigned long old = *p;
  if (overwrite) *p = 777;
  *p = old + 1;
}

static void pairs(void) {
  unsigned *p = words + input;
  put(p, 1, 2);
  check(read_pair(p) == 0x20001UL);
  // Overlapping copies must see the preceding write.
  copy_pair(p + 1, p);
  check(read_pair(p + 1) == 0x10001UL);
  put(p, 0xffff, 0x5678);
  copy_pair(p, p + 1);
  check(read_pair(p) == 0x15678UL);
  counter = 0x1234ffffUL;
  ++counter;
  check(counter == 0x12350000UL);
  increment(&counter, input + 1);
  check(counter == 0x12350001UL);
  counter = 0xffffffffUL;
  ++counter;
  check(counter == 0);
}

static __attribute__((noinline)) void record(const char *s) {
  mark = s[0] + s[1];
}

static int choose(unsigned key) {
  int position;
  switch (key) {
  case 1234: record("Aa"); position = 0; break;
  case 32769U: record("Bb"); position = 1; break;
  case 9765: record("Cc"); position = 2; break;
  case 4978: record("Dd"); position = 3; break;
  case 6123: record("Ee"); position = 4; break;
  default: return -1;
  }
  return position;
}

static int in_range(int value) {
  return (value >= -3) & (value <= 5);
}

static unsigned count(unsigned end) {
  unsigned total = 0;
  for (unsigned i = 0; i != end; ++i) total += input;
  return total;
}

static unsigned twins(unsigned n) {
  unsigned a = 0, b = 0, sum = 0;
  while (a < n) {
    sum += b;
    ++a;
    ++b;
  }
  return sum;
}

// Only the even arm differs. If the compiler combines the two loops,
// the new selector must preserve both incoming values at the join.
static volatile unsigned length = 5;
static volatile unsigned table[] = {2, 1, 6, 5, 8};
static __attribute__((noinline)) unsigned reduce(unsigned n) {
  unsigned sum = 0, odd = 0;
  for (unsigned i = 0; i != n; ++i) {
    unsigned x = table[i];
    if (x & 1) odd += x + 1;
    else sum += x;
  }
  return (odd << 8) ^ sum;
}
static __attribute__((noinline)) unsigned weighted(unsigned n) {
  unsigned sum = 0, odd = 0;
  for (unsigned i = 0; i != n; ++i) {
    unsigned x = table[i];
    if (x & 1) odd += x + 1;
    else sum += x + (x >> 1);
  }
  return (odd << 8) ^ sum;
}

int main(void) {
  static const unsigned keys[] = {1234, 32769U, 9765, 4978, 6123, 1235};
  pairs();
  for (int i = 0; i < 6; ++i) {
    input = keys[i];
    mark = 0;
    check(choose(input) == (i == 5 ? -1 : i));
    check(mark == (i == 5 ? 0 : 'a' + 'A' + 2 * i));
  }
  input = 0;
  check(!in_range(input - 4) && in_range(input - 3));
  check(in_range(input + 5) && !in_range(input + 6));
  check(!in_range(input + 32767) && !in_range(input + 32768U));
  input = 3;
  check(count(input - 3) == 0 && count(input) == 9);
  input = 40;
  check(twins(input) == 780);
  check(reduce(length) == 0x0810);
  check(weighted(length) == 0x0818);
  length = 0;
  check(reduce(length) == 0 && weighted(length) == 0);
  return failures;
}
