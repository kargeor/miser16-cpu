// Primes below 200 with a bit sieve; numbers are printed with a small routine instead of printf.
#include "uart.h"
#define LIMIT 200
static unsigned sieve[LIMIT / 16 + 1];

static void put_number(unsigned n) {
  if (n > 9) put_number(n / 10);
  uart_send('0' + n % 10);
}

int main(void) {
  unsigned count = 0;
  for (unsigned i = 2; i < LIMIT; i++) {
    if (sieve[i >> 4] >> (i & 15) & 1) continue;
    put_number(i); uart_send(' ');
    LED = ++count;
    for (unsigned j = i * i; j < LIMIT; j += i) sieve[j >> 4] |= 1u << (j & 15);
  }
  uart_send('\n');
  return count;                    // 46
}
