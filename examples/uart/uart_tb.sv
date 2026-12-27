// Check the example through its external pins. No CPU or UART internals are probed.
`timescale 1ns / 1ps  // Simulation clock only.
`default_nettype none
module uart_tb #(
  parameter DIV     = 8,
  parameter IO_WAIT = 1,
  parameter LOADER  = 0
);
  reg clk = 0;
  reg rst = 1;
  always #5 clk = !clk;

  wire [15:0] led;
  wire uart_tx;
  reg ld_we = 0;
  reg [8:0] ld_addr = 0;
  reg [15:0] ld_data = 0;
  reg [15:0] program_image[0:511];

  miser16cpu_example #(
    .DIV      (DIV),
    .IO_WAIT  (IO_WAIT),
    .LOADER   (LOADER),
    .CODE_FILE(LOADER ? "" : "code.hex"),
    .DATA_FILE("hello.data.hex")
  ) dut (
    .clk    (clk),
    .rst    (rst),
    .led    (led),
    .uart_rx(1'b1),
    .uart_tx(uart_tx),
    .ld_we  (ld_we),
    .ld_addr(ld_addr),
    .ld_data(ld_data)
  );

  // Either initialize both memories from hex or load the code over ld_*.
  // Drive the loader on falling edges so the inputs are stable at each write.
  integer address;
  initial begin
    if (DIV < 1) $fatal(1, "DIV must be positive");
    if ($test$plusargs("vcd")) begin
      $dumpfile("hello.vcd");
      $dumpvars(0, uart_tb);
    end
    if (LOADER) begin
      $readmemh("code.hex", program_image);
      for (address = 0; address < 512; address = address + 1) begin
        @(negedge clk);
        ld_we   = 1;
        ld_addr = address;
        ld_data = program_image[address];
      end
      @(negedge clk);
      ld_we = 0;
    end
    repeat (3) @(negedge clk);
    if (led !== 0 || uart_tx !== 1) $fatal(1, "Expected LEDs off and TX idle during reset");
    rst = 0;
  end

  // Reconstruct each frame from TX. Verify the line stays stable through
  // every bit period, including the start and stop bits.
  localparam MESSAGE = {"Hello, world!", 8'h0d, 8'h0a};
  localparam LENGTH = $bits(MESSAGE) / 8;
  integer received = 0;
  integer bit_index;
  integer tick;
  reg [9:0] frame;
  initial begin
    wait (!rst);
    while (received < LENGTH) begin
      @(negedge uart_tx);
      for (bit_index = 0; bit_index < 10; bit_index = bit_index + 1) begin
        for (tick = 0; tick < DIV; tick = tick + 1) begin
          @(negedge clk);
          if (led !== 16'h0055) $fatal(1, "Expected the sending LED pattern through the stop bit");
          if (tick == 0) frame[bit_index] = uart_tx;
          if (uart_tx !== frame[bit_index]) $fatal(1, "TX changed inside a bit");
        end
      end
      if (frame[0] !== 0 || frame[9] !== 1) $fatal(1, "UART framing error");
      if (frame[8:1] !== MESSAGE[(LENGTH-1-received)*8+:8])
        $fatal(1, "Unexpected UART byte %0d at offset %0d", frame[8:1], received);
      $write("%c", frame[8:1]);
      received = received + 1;
    end
    while (led !== 16'h00aa) begin
      @(negedge clk);
      if (uart_tx !== 1) $fatal(1, "Extra UART data after greeting");
    end
    repeat (20 * DIV) begin
      @(negedge clk);
      if (uart_tx !== 1 || led !== 16'h00aa) $fatal(1, "Unexpected output after greeting");
    end
    $display("PASS");
    $finish(0);
  end

  reg [15:0] previous_led = 0;
  always @(negedge clk) begin
    if (!rst && led !== previous_led) begin
      if (previous_led == 0 && led === 16'h0055) $display("LED = 0x0055");
      else if (previous_led == 16'h0055 && led === 16'h00aa && received == LENGTH) $display("LED = 0x00aa");
      else $fatal(1, "Unexpected LED transition to %h after %0d bytes", led, received);
      previous_led = led;
    end
  end

  initial begin
    repeat (4096 + 20 * LENGTH * DIV) @(posedge clk);
    $fatal(1, "Timeout after %0d UART bytes", received);
  end
endmodule
`default_nettype wire
