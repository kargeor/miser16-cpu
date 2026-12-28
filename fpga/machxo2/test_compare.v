// Load each core through the external loader, round-trip 42 through RAM,
// and require exactly one output at address 0x4004.
`timescale 1ns / 1ps  // 25 MHz
`default_nettype none
module probe #(
  parameter KIND       = 0,
  parameter MUL        = 0,
  parameter COMPRESSED = 0
) (
  input  wire       clk,
  input  wire       rst,
  input  wire       load,
  input  wire [8:0] index,
  output reg        seen
);
  reg [31:0] code[0:7];
  initial begin
    seen    = 0;
    code[7] = 0;
    if (KIND == 0) begin
      // Miser instructions in pairs, low halfword first.
      code[0] = MUL ? 32'h8007_8006 : 32'h8002_8028;  // 6 7  or  40 2
      code[1] = MUL ? 32'h4260_4019 : 32'h4000_4860;  // *    or  + nop
      code[2] = 32'h4170_8100;  // 0x100 !
      code[3] = 32'h8100_4160;  // drop 0x100
      code[4] = 32'h4200_4008;  // @
      code[5] = 32'h4170_c004;  // 0xc004 !
      code[6] = 32'h4000_000c;  // halt: jmp halt
    end else begin
      if (COMPRESSED) begin
        // c.li x1,21 puts the next 32-bit addi across a fetch boundary.
        code[0] = 32'h8093_40d5;
        code[1] = 32'h0001_1150;  // addi x1,x1,277 ends here, followed by c.nop
      end else code[0] = 32'h12a00093;  // addi x1, x0, 0x12a
      code[1+COMPRESSED] = 32'h10102023;  // sw x1, 256(x0)
      code[2+COMPRESSED] = 32'h100000a3;  // sb x0, 257(x0) clears bit 8 and preserves the low byte
      code[3+COMPRESSED] = 32'h10002103;  // lw x2, 256(x0)
      code[4+COMPRESSED] = 32'h800041b7;  // lui x3, 0x80004
      code[5+COMPRESSED] = 32'h0021a223;  // sw x2, 4(x3)
      code[6+COMPRESSED] = 32'h0000006f;  // j .
    end
  end

  wire [31:0] pair = code[index[3:1]];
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
    .word_in (index[0] ? pair[31:16] : pair[15:0]),
    .address (address),
    .word_out(word_out),
    .write   (write)
  );

  always @(posedge clk)
    if (write) begin
      if (rst || seen || address !== 15'h4004 || word_out !== 16'd42)
        $fatal(1, "%m unexpected write %h = %h", address, word_out);
      seen <= 1;
      $display("%m wrote %d at %h", word_out, address);
    end
endmodule

module test_compare;
  reg clk = 0, rst = 1, load = 1;
  reg [8:0] index;
  wire [5:0] seen;
  probe #(0, 0) miser (
    clk,
    rst,
    load,
    index,
    seen[0]
  );
  probe #(0, 1) miser_mul (
    clk,
    rst,
    load,
    index,
    seen[1]
  );
  probe #(1, 0) serv (
    clk,
    rst,
    load,
    index,
    seen[2]
  );
  probe #(4, 0) qerv (
    clk,
    rst,
    load,
    index,
    seen[3]
  );
  probe #(1, 0, 1) serv_c (
    clk,
    rst,
    load,
    index,
    seen[4]
  );
  probe #(4, 0, 1) qerv_c (
    clk,
    rst,
    load,
    index,
    seen[5]
  );

  always #20 clk = !clk;
  initial begin
    for (index = 0; index < 16; index = index + 1) @(negedge clk);
    load = 0;
    @(negedge clk);
    rst = 0;
    repeat (1000) @(negedge clk);
    if (seen !== 6'b111111) $fatal(1, "timeout, write mask %b", seen);
    $display("All six MachXO2 harness tests passed");
    $finish(0);
  end
endmodule
`default_nettype wire
