// The two LED patterns mark the start and end of the serial transmission.
#include "uart.h"

static const char greeting[] = "Hello, world!\r\n";

int main(void) {
  LED = 0x0055;
  for (const char *letter = greeting; *letter; ++letter)
    uart_send(*letter);

  // The last store starts the last frame. Wait for its stop bit to finish.
  while (UART_STATUS & 1) {}
  LED = 0x00AA;
  return 0;
}
