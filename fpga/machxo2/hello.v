// Synthesis top for the UART example. Both RAM images come from hello.c.
// Tie off the loader so only the pins used by the running demo reach the package.
`default_nettype none
module machxo2_hello (
  input  wire        clk,
  input  wire        rst,
  output wire [15:0] led,
  output wire        uart_tx
);
  miser16cpu_example #(
    .DIV      (217),                               // 25 MHz, 115200 baud
    .CODE_FILE("build/uart/hello/code.hex"),
    .DATA_FILE("build/uart/hello/hello.data.hex")
  ) demo (
    .clk    (clk),
    .rst    (rst),
    .led    (led),
    .uart_rx(1'b1),
    .uart_tx(uart_tx),
    .ld_we  (1'b0),
    .ld_addr(9'd0),
    .ld_data(16'd0)
  );
endmodule
`default_nettype wire
