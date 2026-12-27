// Memory-mapped LEDs and UART used by the examples and the compiler's simulator.
#pragma once
#define LED         (*(volatile unsigned *)0xC000)   // write: 16 LEDs
#define UART_DATA   (*(volatile unsigned *)0xC001)   // write: send the low byte
#define UART_STATUS (*(volatile unsigned *)0xC002)   // read: bit 0 = busy
#define UART_RX     (*(volatile unsigned *)0xC003)   // blocking byte read on the RX-enabled SoC

// The library's printf and puts call this function; every program writes its own.
static inline void uart_send(int c) {
#ifndef UART_WAITS                 // define it when the system has IO_WAIT = 1: the store itself waits
  while (UART_STATUS & 1) ;
#endif
  UART_DATA = c;
}
