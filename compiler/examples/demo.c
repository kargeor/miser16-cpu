// The full demo for the default core (512 instructions): strings, a table, 32-bit sums, a CRC, a sort
// and a small command interpreter (state machine), everything reported on the UART.
#include "uart.h"
#include <stdint.h>

static void print(const char *s) { while (*s) uart_send(*s++); }
static void print_hex(unsigned v) {
  for (int i = 4; i; i--) { unsigned d = v >> 12; uart_send(d < 10 ? '0' + d : 'a' - 10 + d); v <<= 4; }
}
static void line(const char *name, uint32_t v) {
  print(name);
  if (v >> 16) print_hex(v >> 16);
  print_hex(v); uart_send('\n');
}

static int table[8] = {42, -7, 300, 5, -1000, 77, 8, 0};
static void sort(int *a, int n) {
  for (int i = 1; i < n; i++) {
    int x = a[i], j = i;
    for (; j > 0 && a[j - 1] > x; j--) a[j] = a[j - 1];
    a[j] = x;
  }
}

static unsigned crc16(const int *p, int n) {
  unsigned crc = 0xffff;
  while (n--) {
    crc ^= *p++;
    for (int i = 16; i; i--) crc = crc & 1 ? crc >> 1 ^ 0xA001 : crc >> 1;
  }
  return crc;
}

// "12+30-2=" style input, one state per kind of character
enum { NUMBER, OPERATOR };
static int calculate(const char *s) {
  int total = 0, number = 0, sign = 1, state = OPERATOR;
  for (;; s++) {
    switch (state) {
    case OPERATOR: if (*s >= '0' && *s <= '9') { number = 0; state = NUMBER; } else break;   // falls into NUMBER
    case NUMBER:
      if (*s >= '0' && *s <= '9') { number = number * 10 + (*s - '0'); break; }
      total += sign * number;
      if (*s == '=') return total;
      sign = *s == '-' ? -1 : 1; state = OPERATOR;
    }
  }
}

int main(void) {
  print("Miser 16 CPU C demo\n");
  uint32_t sum = 0;
  for (unsigned i = 1; i <= 1000; i++) sum += i * 7ul;
  line("sum  ", sum);                        // 7 * 500500 = 3503500 = 0x3575 8c
  sort(table, 8);
  line("min  ", (unsigned)table[0]);
  line("max  ", (unsigned)table[7]);
  line("crc  ", crc16(table, 8));
  line("calc ", (unsigned)calculate("12+30-2="));
  LED = 0xAA;
  return 0;
}
