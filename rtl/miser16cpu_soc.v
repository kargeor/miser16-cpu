// Optional memory wrapper for miser16cpu.v. Both RAMs use 16-bit words.
// At the default sizes, the first and last 32 words of data RAM hold the
// return and data stacks. The remaining 448 words are available to software.
// Enable IO_READ or IO_WRITE to route the corresponding accesses with
// address bit 15 set to external peripherals. io_addr carries bits 14:0.
`default_nettype none
module miser16cpu_soc #(
  parameter PW        = 9,
  parameter AW        = 9,
  parameter HAS_A     = 1,
  parameter HAS_CARRY = 1,
  parameter IO_WRITE  = 1,
  parameter IO_READ   = 0,
  parameter IO_WAIT   = 0,
  parameter MUL       = 0,   // 1 enables 16x16 multiply (mul / mulh)
  parameter LOADER    = 0,   // enable the synchronous code RAM write port
  parameter CODE_FILE = "",  // hex file for the code RAM (one 16-bit word per line)
  parameter DATA_FILE = "",  // hex file for the data RAM
  parameter SPW       = 5,   // data stack address bits
  parameter RPW       = 5    // return stack address bits
) (
  input  wire          clk,
  input  wire          rst,
  output wire [  14:0] io_addr,
  output wire [  15:0] io_wdata,
  output wire          io_we,
  output wire          io_re,
  input  wire [  15:0] io_rdata,
  input  wire          io_ready,
  input  wire          ld_we,
  input  wire [PW-1:0] ld_addr,
  input  wire [  15:0] ld_data
);
  // ---------------------------------------------------------------------------
  // Instruction RAM
  // ---------------------------------------------------------------------------
  // The CPU drives the next PC. Reset fetches word zero, so keep reset
  // asserted for at least one more rising edge after the final loader write.
  reg [15:0] cmem[0:(1<<PW)-1];
  initial if (CODE_FILE != "") $readmemh(CODE_FILE, cmem);
  wire [PW-1:0] i_addr;
  reg [15:0] i_data;
  always @(posedge clk) i_data <= cmem[i_addr];
  generate
    if (LOADER) begin : loader
      always @(posedge clk) if (rst && ld_we) cmem[ld_addr] <= ld_data;
    end
  endgenerate

  // ---------------------------------------------------------------------------
  // True dual-port data RAM
  // ---------------------------------------------------------------------------
  // Both reads take one clock. A write also forwards the new value to that
  // port's read register, so the next instruction sees a just-pushed word.
  // Reset leaves the contents intact, including any initialized C variables.
`ifdef YOSYS
  // ISA 1.0 reserves loads and stores into either stack. This lets Yosys
  // ignore cross-port collisions when mapping the two write-first ports
  // to block RAM. Keep the explicit same-port forwarding below.
  (* no_rw_check *)
`endif
  reg [15:0] dmem[0:(1<<AW)-1];
  initial if (DATA_FILE != "") $readmemh(DATA_FILE, dmem);
  wire [AW-1:0] s_addr, m_addr;
  wire [15:0] s_wdata, m_wdata;
  wire s_we, m_we;
  reg [15:0] s_rdata, m_rdata;
  always @(posedge clk) begin
    if (s_we) begin
      dmem[s_addr] <= s_wdata;
      s_rdata      <= s_wdata;
    end else s_rdata <= dmem[s_addr];
  end
  always @(posedge clk) begin
    if (m_we) begin
      dmem[m_addr] <= m_wdata;
      m_rdata      <= m_wdata;
    end else m_rdata <= dmem[m_addr];
  end

  miser16cpu #(
    .PW       (PW),
    .AW       (AW),
    .SPW      (SPW),
    .RPW      (RPW),
    .HAS_A    (HAS_A),
    .HAS_CARRY(HAS_CARRY),
    .IO_WRITE (IO_WRITE),
    .IO_READ  (IO_READ),
    .IO_WAIT  (IO_WAIT),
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
    .io_addr (io_addr),
    .io_wdata(io_wdata),
    .io_we   (io_we),
    .io_re   (io_re),
    .io_rdata(IO_READ ? io_rdata : 16'd0),
    .io_ready(IO_WAIT ? io_ready : 1'b1)
  );
endmodule
`default_nettype wire
