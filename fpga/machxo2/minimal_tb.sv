// Exercise the same three pins as the board. The host uses an independent
// 115200 baud timebase, so this test also checks the oscillator/divider pair.
`timescale 1ns / 1ps  // Fractional oscillator and serial bit periods.
`default_nettype none
module OSCH #(
  parameter NOM_FREQ = "2.08"
) (
  input  wire STDBY,
  output reg  OSC = 0,
  output wire SEDSTDBY
);
  initial if (NOM_FREQ != "24.18") $fatal(1, "Unexpected OSCH setting");
  always #(500.0 / 24.18) if (!STDBY) OSC = !OSC;
  assign SEDSTDBY = STDBY;
endmodule

module minimal_tb;
  localparam realtime BIT_NS = 1.0e9 / 115200;
  reg uart_rx = 1;
  wire uart_tx, led;
  machxo2_minimal #(
    .CODE_FILE("build/test-board/prog.hex"),
    .DATA_FILE("build/test-board/prog.data.hex")
  ) dut (
    .uart_rx(uart_rx),
    .uart_tx(uart_tx),
    .led    (led)
  );

  task automatic send_byte(input [7:0] data);
    begin
      uart_rx = 0;
      #(BIT_NS);
      for (integer bit_index = 0; bit_index < 8; bit_index++) begin
        uart_rx = data[bit_index];
        #(BIT_NS);
      end
      uart_rx = 1;
      #(BIT_NS);
    end
  endtask

  task automatic expect_byte(input [7:0] data);
    reg [7:0] received;
    begin
      @(negedge uart_tx);
      #(BIT_NS / 2);
      if (uart_tx !== 0) $fatal(1, "Bad start bit");
      for (integer bit_index = 0; bit_index < 8; bit_index++) begin
        #(BIT_NS);
        received[bit_index] = uart_tx;
      end
      #(BIT_NS);
      if (uart_tx !== 1) $fatal(1, "Bad stop bit");
      if (received !== data) $fatal(1, "Expected %02x, received %02x", data, received);
    end
  endtask

  integer value;
  reg [7:0] expected;
  initial begin
    #(BIT_NS);
    if (led !== 0 || uart_tx !== 1) $fatal(1, "Bad startup state");
    // A glitch and a frame with a low stop bit should both be ignored.
    uart_rx = 0;
    #(BIT_NS / 4);
    uart_rx = 1;
    #(BIT_NS * 2);
    uart_rx = 0;
    #(BIT_NS * 14);
    uart_rx = 1;
    #(BIT_NS * 12);
    if (led !== 0 || uart_tx !== 1) $fatal(1, "Accepted invalid frame");

    // Send two consecutive frames while the CPU starts transmitting.
    fork
      begin
        send_byte("A");
        send_byte("z");
      end
      begin
        expect_byte("a");
        expect_byte("Z");
      end
    join
    for (value = 0; value < 256; value++) begin
      expected = value;
      if (value >= 65 && value <= 90) expected = value + 32;
      if (value >= 97 && value <= 122) expected = value - 32;
      fork
        send_byte(value);
        expect_byte(expected);
      join
      if (led !== !value[0]) $fatal(1, "LED failed to toggle for %02x", value);
    end
    $display("PASS: UART case swap at 115200 baud, all 256 byte values and LED toggles");
    $finish(0);
  end

  initial begin
    #60000000;
    $fatal(1, "UART timeout at input %02x", value);
  end
endmodule
`default_nettype wire
