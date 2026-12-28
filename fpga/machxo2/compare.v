// MachXO2 comparison harness. Load 512 halfwords of code while rst is high.
// Each CPU has 1 KiB of instruction RAM, 1 KiB of data RAM and a 16-bit output.
// KIND = 0 for Miser, 1 for SERV or 4 for QERV. MUL applies only to Miser.
// COMPRESSED enables the RV32IC decoder and handles cross-word fetches.
`default_nettype none
module compare #(
  parameter KIND       = 0,
  parameter MUL        = 0,
  parameter COMPRESSED = 0
) (
  input  wire        clk,
  input  wire        rst,
  input  wire        load,
  input  wire [ 8:0] index,
  input  wire [15:0] word_in,
  output wire [14:0] address,
  output wire [15:0] word_out,
  output wire        write
);
  genvar halfword, lane;
  generate
    if (KIND == 0) begin : miser
      miser16cpu_soc #(
        .LOADER(1),
        .MUL   (MUL)
      ) soc (
        .clk     (clk),
        .rst     (rst),
        .ld_we   (load),
        .ld_addr (index),
        .ld_data (word_in),
        .io_addr (address),
        .io_wdata(word_out),
        .io_we   (write),
        .io_re   (),
        .io_rdata(16'd0),
        .io_ready(1'b1)
      );
    end else begin : rv
      wire [31:0] pc, addr, wdata;
      wire [3:0] mask;
      wire fetch, access, store;
      reg fetch_ack, data_ack;
      reg [31:0] insn, rdata;
      wire accept = access && !data_ack && !rst;
      assign address  = addr[14:0];
      assign word_out = wdata[15:0];
      assign write    = accept && store && addr[31];

      serv_rf_top #(
        .WITH_CSR  (0),
        .W         (KIND),
        .COMPRESSED(COMPRESSED),
        .ALIGN     (COMPRESSED),
        .MDU       (0)
      ) cpu (
        .clk         (clk),
        .i_rst       (rst),
        .i_timer_irq (1'b0),
        .o_ibus_adr  (pc),
        .o_ibus_cyc  (fetch),
        .i_ibus_rdt  (insn),
        .i_ibus_ack  (fetch_ack),
        .o_dbus_adr  (addr),
        .o_dbus_dat  (wdata),
        .o_dbus_sel  (mask),
        .o_dbus_we   (store),
        .o_dbus_cyc  (access),
        .i_dbus_rdt  (rdata),
        .i_dbus_ack  (data_ack),
        .o_ext_rs1   (),
        .o_ext_rs2   (),
        .o_ext_funct3(),
        .i_ext_rd    (32'd0),
        .i_ext_ready (1'b0),
        .o_mdu_valid ()
      );

      always @(posedge clk) begin
        fetch_ack <= fetch && !fetch_ack && !rst;
        data_ack  <= accept;
      end

      // The loader writes the low halfword first. Data accesses have byte enables.
      for (halfword = 0; halfword < 2; halfword = halfword + 1) begin : code
        (* ram_style = "block", no_rw_check *) reg [15:0] mem[0:255];
        always @(posedge clk) begin
          if (rst && load && index[0] == halfword) mem[index[8:1]] <= word_in;
          insn[16*halfword+:16] <= mem[pc[9:2]];
        end
      end
      (* ram_style = "block", no_rw_check *) reg [31:0] data[0:255];
      always @(posedge clk) rdata <= data[addr[9:2]];
      for (lane = 0; lane < 4; lane = lane + 1) begin : bytes
        always @(posedge clk)
          if (accept && store && !addr[31] && mask[lane])
            data[addr[9:2]][8*lane+:8] <= wdata[8*lane+:8];
      end
    end
  endgenerate
endmodule
`default_nettype wire
