// Three user pins on the LCMXO2-1200HC-6TG100C. No clock or reset input.
`default_nettype none
module machxo2_minimal #(
  parameter PW        = 9,
  parameter AW        = 9,
  parameter CODE_FILE = "build/bitstream/prog.hex",
  parameter DATA_FILE = "build/bitstream/prog.data.hex"
) (
  input  wire uart_rx,
  output wire uart_tx,
  output wire led
);
  wire clk;
  OSCH #(
    .NOM_FREQ("24.18")
  ) oscillator (
    .STDBY   (1'b0),
    .OSC     (clk),
    .SEDSTDBY()
  );

  // Configuration initializes these four flip-flops to zero. Hold the
  // synchronous reset through four rising edges, then run until reloaded.
  reg [3:0] startup = 0;
  always @(posedge clk) startup <= {startup[2:0], 1'b1};
  wire rst = !startup[3];

  wire [15:0] leds;
  assign led = leds[0];
  miser16cpu_example #(
    .PW       (PW),
    .AW       (AW),
    .DIV      (210),        // 24.18 MHz / 115200, rounded to the nearest clock
    .ENABLE_RX(1),
    .CODE_FILE(CODE_FILE),
    .DATA_FILE(DATA_FILE)
  ) demo (
    .clk    (clk),
    .rst    (rst),
    .led    (leds),
    .uart_tx(uart_tx),
    .uart_rx(uart_rx),
    .ld_we  (1'b0),
    .ld_addr({PW{1'b0}}),
    .ld_data(16'd0)
  );
endmodule
`default_nettype wire
