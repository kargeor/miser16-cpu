// Run a compiler image on the UART SoC. Only the serial pins carry user bytes.
`timescale 1ns / 1ps  // Simulation clock
`default_nettype none
module run_c_tb #(
  parameter PW         = 9,
  parameter AW         = 9,
  parameter SPW        = 5,
  parameter RPW        = 5,
  parameter MUL        = 0,
  parameter HAS_A      = 1,
  parameter HAS_CARRY  = 1,
  parameter DIV        = 8,
  parameter CODE_WORDS = 1 << PW
);
  reg clk = 0;
  reg rst = 1;
  reg uart_rx = 1;
  wire uart_tx;
  wire [15:0] led;
  always #5 clk = !clk;

  miser16cpu_example #(
    .PW           (PW),
    .AW           (AW),
    .SPW          (SPW),
    .RPW          (RPW),
    .MUL          (MUL),
    .HAS_A        (HAS_A),
    .HAS_CARRY    (HAS_CARRY),
    .DIV          (DIV),
    .ENABLE_RX    (1),
    .CYCLE_COUNTER(1),
    .CODE_FILE    ("prog.hex"),
    .DATA_FILE    ("prog.data.hex")
  ) dut (
    .clk    (clk),
    .rst    (rst),
    .uart_rx(uart_rx),
    .uart_tx(uart_tx),
    .led    (led),
    .ld_we  (1'b0),
    .ld_addr({PW{1'b0}}),
    .ld_data(16'd0)
  );

  // Sample each TX bit near its center. The driver sends the decoded byte
  // to stdout and keeps simulator messages on stderr.
  initial begin : decode_tx
    reg [9:0] frame;
    wait (!rst);
    forever begin
      @(negedge uart_tx);
      repeat (DIV / 2) @(negedge clk);
      frame[0] = uart_tx;
      for (integer index = 1; index < 10; index++) begin
        repeat (DIV) @(negedge clk);
        frame[index] = uart_tx;
      end
      if (^frame === 1'bx || frame[0] != 0 || frame[9] != 1) $fatal(1, "Bad UART frame %b", frame);
      $display("TX %02x", frame[8:1]);
      $fflush();
    end
  end

  // Start a frame only when software is waiting for a byte. This lets
  // programs take as long as they need between reads without an overrun.
  reg exhausted = 0;
  initial begin : drive_rx
    integer input_file, value;
    reg [9:0] frame;
    if ($test$plusargs("rx")) begin
      input_file = $fopen("input.bin", "rb");
      if (!input_file) $fatal(1, "Cannot open UART input");
    end
    wait (!rst);
    while (!exhausted) begin
      @(negedge clk);
      if (dut.io_re && dut.io_addr == 15'h4003 && !dut.io_ready) begin
        value = -1;
        if ($test$plusargs("rx")) value = $fgetc(input_file);
        if (value == -1) begin
          exhausted = 1;
        end else begin
          frame = {1'b1, value[7:0], 1'b0};
          for (integer index = 0; index < 10; index++) begin
            uart_rx = frame[index];
            repeat (DIV) @(negedge clk);
          end
        end
      end
    end
  end

  integer cycles = 0;
  reg [15:0] last_led = 0;
  always @(negedge clk) begin
    if (!rst && $test$plusargs("trace-led") && led !== last_led) begin
      $display("cycle %0d LED = 0x%04x", cycles, led);
      last_led = led;
    end
  end

  // Sample the current instruction before the rising edge commits it.
  // A stalled load/store can also repeat its PC. Only JMP to self halts.
  wire [PW-1:0] pc = dut.soc.cpu.pc;
  wire [15:0] instruction = dut.soc.i_data;
  initial begin : execute
    integer limit;
    reg signed [15:0] result;
    if (!$value$plusargs("limit=%d", limit)) $fatal(1, "Missing cycle limit");
    if ($test$plusargs("vcd")) begin
      $dumpfile("run.vcd");
      $dumpvars(0, dut);
    end
    repeat (3) @(negedge clk);
    rst = 0;
    while (cycles < limit) begin
      @(posedge clk);
      cycles = cycles + 1;
      if (^pc === 1'bx || pc >= CODE_WORDS || ^instruction === 1'bx)
        $fatal(1, "Invalid instruction fetch at PC %0d", pc);
      if (exhausted || (!dut.soc.cpu.hold && instruction == pc)) begin
        result = dut.soc.cpu.stack_top;
        // A final store may still be shifting out the last character.
        if (dut.busy) repeat (10 * DIV + 1) @(negedge clk);
        if (dut.busy !== 0) $fatal(1, "UART failed to finish transmitting");
        $display("LED = 0x%04x", led);
        if (exhausted && !$test$plusargs("rx")) $fatal(1, "Waiting for UART input. Use --input or --input-file.");
        if (exhausted) $display("UART input exhausted after %0d cycles", cycles);
        else $display("halted after %0d cycles, T = %0d", cycles, result);
        $finish(0);
      end
    end
    $fatal(1, "Cycle limit reached after %0d cycles at PC %0d", cycles, pc);
  end
endmodule
`default_nettype wire
