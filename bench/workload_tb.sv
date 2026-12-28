// Load the same system used for place and route. A free-running testbench
// counter measures elapsed clocks between externally visible output writes.
`timescale 1ns / 1ps  // 25 MHz
`default_nettype none
module workload_tb #(
  parameter KIND       = 0,
  parameter MUL        = 0,
  parameter COMPRESSED = 0
);
  reg clk = 0;
  reg rst = 1;
  reg load = 1;
  reg [8:0] index = 0;
  reg [15:0] image[0:511];
  wire [14:0] address;
  wire [15:0] word_out;
  wire write;
  compare #(
    .KIND      (KIND),
    .MUL       (MUL),
    .COMPRESSED(COMPRESSED)
  ) dut (
    .clk     (clk),
    .rst     (rst),
    .load    (load),
    .index   (index),
    .word_in (image[index]),
    .address (address),
    .word_out(word_out),
    .write   (write)
  );
  always #20 clk = !clk;

  integer cycle;
  integer start_cycle = -1;
  reg [31:0] expected;
  reg need_high;
  initial begin
    if (!$value$plusargs("expected=%h", expected)) $fatal(1, "Missing expected result");
    need_high = $test$plusargs("wide");
    if (COMPRESSED) $readmemh("rvc.hex", image);
    else if (KIND != 0) $readmemh("rv.hex", image);
    else if (MUL) $readmemh("mul.hex", image);
    else $readmemh("miser.hex", image);
    for (integer pos = 0; pos < 512; pos++) begin
      index = pos;
      @(negedge clk);
    end
    load = 0;
    @(negedge clk);
    rst = 0;
    for (cycle = 0; cycle < 3000000; cycle++) begin
      @(posedge clk);
      if (write === 1'b1) begin
        if (address !== 15'h4004) $fatal(1, "Unexpected output address %h", address);
        if (start_cycle == -1) begin
          if (word_out !== 16'h55aa) $fatal(1, "Bad start marker %h", word_out);
          start_cycle = cycle;
        end else if (need_high) begin
          if (word_out !== expected[31:16]) $fatal(1, "Bad high word %h", word_out);
          need_high = 0;
        end else begin
          if (word_out !== expected[15:0]) $fatal(1, "Bad low word %h", word_out);
          $display("PASS start=%0d stop=%0d cycles=%0d result=%08x", start_cycle, cycle, cycle - start_cycle,
                   expected);
          $finish(0);
        end
      end
    end
    $fatal(1, "Timeout at %0d cycles, start=%0d", cycle, start_cycle);
  end
endmodule
`default_nettype wire
