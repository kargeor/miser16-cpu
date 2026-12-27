// A read waits for the next byte. Flip bit 5 only for ASCII letters.
#include "uart.h"

#define UART_RX (*(volatile unsigned *)0xC003)

int main(void) {
  unsigned light = 0;
  for (;;) {
    unsigned byte = UART_RX;
    if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z'))
      byte ^= 0x20;
    uart_send(byte);
    light ^= 1;
    LED = light;
  }
}
