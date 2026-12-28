// Simulation-only memories, timer and console for the larger C benchmark.
// KIND is the RV datapath width (1 or 4). Zero selects Miser.
`default_nettype none
module sim #(
  parameter KIND       = 0,
  parameter MUL        = 0,
  parameter COMPRESSED = 0
) (
  input  wire        clk,
  input  wire        rst,
  output reg         halted,
  output reg  [31:0] status,
  output reg  [31:0] cycles
);
  always @(posedge clk) cycles <= rst ? 0 : cycles + 1'b1;

  generate
    if (KIND == 0) begin : miser
      wire [14:0] address;
      wire [15:0] payload;
      wire io_read, io_write;
      reg [15:0] timer_high;

      // Reading the low word captures the high word on the same edge,
      // keeping the sample consistent even if the timer rolls over.
      wire [15:0] timer_word = address[0] ? timer_high : cycles[15:0];
      miser16cpu_soc #(
        .PW       (12),
        .AW       (12),
        .MUL      (MUL),
        .IO_READ  (1),
        .IO_WRITE (1),
        .IO_WAIT  (0),
        .CODE_FILE("program.hex"),
        .DATA_FILE("data.hex")
      ) soc (
        .clk     (clk),
        .rst     (rst),
        .io_addr (address),
        .io_re   (io_read),
        .io_we   (io_write),
        .io_rdata(timer_word),
        .io_wdata(payload),
        .io_ready(1'b1),
        .ld_we   (1'b0),
        .ld_addr (12'd0),
        .ld_data (16'd0)
      );

      always @(posedge clk) begin
        if (rst) begin
          halted     <= 0;
          status     <= 0;
          timer_high <= 0;
        end else begin
          if (io_read && address == 15'h4010) timer_high <= cycles[31:16];
          if (io_write && address == 15'h4001) $write("%c", payload[7:0]);
          // The C runtime ends with an unconditional jump to itself.
          // Count that instruction once, exactly as the compiler model does.
          if (soc.i_data == {4'b0000, soc.cpu.pc}) begin
            halted <= 1;
            status <= {16'd0, soc.cpu.stack_top};
          end
        end
      end
    end else begin : rv
      // Both instruction widths share this 64 KiB memory. Each request
      // gets an acknowledgment and read data on the following clock.
      reg [31:0] memory[0:16383];
      initial $readmemh("program.hex", memory);

      wire [31:0] pc, address, payload;
      wire [3:0] lanes;
      wire fetch, access, store;
      reg fetch_ack, data_ack;
      reg [31:0] instruction, read_data;
      wire accept = access && !data_ack && !rst;

      serv_rf_top #(
        .W         (KIND),
        .WITH_CSR  (0),
        .COMPRESSED(COMPRESSED),
        .ALIGN     (COMPRESSED),
        .MDU       (0)
      ) cpu (
        .clk         (clk),
        .i_rst       (rst),
        .i_timer_irq (1'b0),
        .o_ibus_adr  (pc),
        .o_ibus_cyc  (fetch),
        .i_ibus_rdt  (instruction),
        .i_ibus_ack  (fetch_ack),
        .o_dbus_adr  (address),
        .o_dbus_dat  (payload),
        .o_dbus_sel  (lanes),
        .o_dbus_we   (store),
        .o_dbus_cyc  (access),
        .i_dbus_rdt  (read_data),
        .i_dbus_ack  (data_ack),
        .o_ext_rs1   (),
        .o_ext_rs2   (),
        .o_ext_funct3(),
        .i_ext_rd    (32'd0),
        .i_ext_ready (1'b0),
        .o_mdu_valid ()
      );

      integer lane;
      always @(posedge clk) begin
        fetch_ack   <= fetch && !fetch_ack && !rst;
        data_ack    <= accept;
        instruction <= memory[pc[15:2]];
        if (rst) begin
          halted <= 0;
          status <= 0;
        end else if (accept) begin
          if (address == 32'h80000000) begin
            if (store) $write("%c", payload[7:0]);
            else read_data <= cycles;
          end else if (address == 32'h80000008 && store) begin
            halted <= 1;
            status <= payload;
          end else if (address[31:16] != 0) begin
            $fatal(1, "Unmapped data address %h", address);
          end else begin
            read_data <= memory[address[15:2]];
            for (lane = 0; lane < 4; lane = lane + 1) begin
              if (store && lanes[lane]) memory[address[15:2]][8*lane+:8] <= payload[8*lane+:8];
            end
          end
        end
      end
    end
  endgenerate
endmodule
`default_nettype wire
