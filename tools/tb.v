// Icarus testbench for tools/runsim.py. The CPU sees the same one-clock
// memory interfaces that a pair of FPGA block RAMs would provide.
`timescale 1ns / 1ps  // Simulation clock only.
`default_nettype none
module tb #(
  parameter PW        = 9,
  parameter AW        = 9,
  parameter HAS_A     = 1,
  parameter HAS_CARRY = 1,
  parameter MUL       = 0
);
  reg clk = 0;
  reg rst = 1;
  always #5 clk = !clk;

  wire [PW-1:0] i_addr;
  wire [AW-1:0] s_addr, m_addr;
  wire [15:0] s_wdata, m_wdata;
  wire s_we, m_we, io_we;
  reg [15:0] i_data, s_rdata, m_rdata;
  reg [PW-1:0] current_pc;

  miser16cpu #(
    .PW       (PW),
    .AW       (AW),
    .HAS_A    (HAS_A),
    .HAS_CARRY(HAS_CARRY),
    .MUL      (MUL)
  ) cpu (
    .clk     (clk),
    .rst     (rst),
    .i_addr  (i_addr),
    .i_data  (i_data),
    .s_addr  (s_addr),
    .s_wdata (s_wdata),
    .s_we    (s_we),
    .s_rdata (s_rdata),
    .m_addr  (m_addr),
    .m_wdata (m_wdata),
    .m_we    (m_we),
    .m_rdata (m_rdata),
    .io_addr (),
    .io_wdata(),
    .io_we   (io_we),
    .io_re   (),
    .io_rdata(16'd0),
    .io_ready(1'b1)
  );

  // The core presents the next address. Register it alongside the word
  // so the trace can identify the instruction executing on this edge.
  reg [15:0] code_ram[0:(1<<PW)-1];
  reg [15:0] data_ram[0:(1<<AW)-1];
  always @(posedge clk) begin
    current_pc <= i_addr;
    i_data     <= code_ram[i_addr];
  end

  // Each data port returns its own newly written value on a write.
  always @(posedge clk) begin
    if (s_we) data_ram[s_addr] <= s_wdata;
    s_rdata <= s_we ? s_wdata : data_ram[s_addr];
  end
  always @(posedge clk) begin
    if (m_we) data_ram[m_addr] <= m_wdata;
    m_rdata <= m_we ? m_wdata : data_ram[m_addr];
  end

  integer cycle;
  integer limit;
  initial begin
    $readmemh("code.hex", code_ram);
    $readmemh("data.hex", data_ram);
    if (!$value$plusargs("limit=%d", limit)) limit = 100000;
    if ($test$plusargs("vcd")) begin
      $dumpfile("trace.vcd");
      $dumpvars(0, tb);
    end
    repeat (3) @(posedge clk);
    @(negedge clk);
    rst = 0;

    // Sample before nonblocking updates. Binary data preserves X bits so
    // the Python checker can apply the ISA's defined-bit masks exactly.
    for (cycle = 1; cycle <= limit; cycle = cycle + 1) begin
      @(posedge clk);
      $display("TRACE %0d %0d %0d %b %0d %b %b %0d %b %b", cycle, current_pc, i_addr, s_we, s_addr, s_wdata, m_we,
               m_addr, m_wdata, io_we);
      if (i_data == {{(16 - PW) {1'b0}}, current_pc}) begin
        $display("HALT %0d %0d", cycle, current_pc);
        $finish;
      end
    end
    $display("TIMEOUT %0d", limit);
    $finish;
  end
endmodule
`default_nettype wire
