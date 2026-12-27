// The smallest useful program: a string on the UART.
#include "uart.h"
static const char msg[] = "Hello from C\n";

int main(void) {
  for (const char *p = msg; *p; p++) uart_send(*p);
  LED = 0xAA;
  return 0;                        // the core then stays in a jump to itself, with 0 in T
}
