// printf from the library. It needs about 500 words of code, so build it with --pw 10.
#include "uart.h"
#include <stdio.h>
int putchar(int c) { uart_send(c); return c; }

static long factorial(int n) { return n < 2 ? 1 : n * factorial(n - 1); }

int main(void) {
  for (int i = 1; i <= 12; i++) printf("%d! = %ld\n", i, factorial(i));
  printf("%s %c %x %u\n", "text", '*', 0xbeef, 65535u);
  return 0;
}
