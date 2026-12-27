// Miser 16 CPU example SoC with 512 words each of instruction and data RAM.
// DIV is the number of system clocks per serial bit. Use a positive integer.
// The default is short for simulation. Set it to round(clock_hz / baud) on a board.
`default_nettype none
module miser16cpu_example #(
  parameter IO_READ   = 1,
  parameter IO_WAIT   = 1,
  parameter LOADER    = 0,
  parameter MUL       = 0,
  parameter DIV       = 8,
  parameter CODE_FILE = "",
  parameter DATA_FILE = ""
) (
  input  wire        clk,
  input  wire        rst,
  output reg  [15:0] led,
  output wire        uart_tx,
  input  wire        ld_we,
  input  wire [ 8:0] ld_addr,
  input  wire [15:0] ld_data
);

  // ---------------------------------------------------------------------------
  // I/O registers
  // ---------------------------------------------------------------------------
  // The CPU uses bit 15 to select I/O. The bus carries the remaining 15 bits.
  localparam [14:0] LED_PORT = 15'h4000;  // 0xC000, write the LED pattern
  localparam [14:0] TX_PORT = 15'h4001;  // 0xC001, write a byte
  localparam [14:0] STATUS_PORT = 15'h4002;  // 0xC002, read busy in bit 0
  wire [14:0] io_addr;
  wire [15:0] io_wdata;
  wire io_we;
  wire io_re;
  wire tx_write = io_we && io_addr == TX_PORT;

  // Backpressure applies only to the transmit register. With IO_WAIT off,
  // software must poll STATUS_PORT before sending another byte.
  reg busy;
  wire io_ready = !(tx_write && busy);
  wire [15:0] io_rdata = (io_re && io_addr == STATUS_PORT) ? {15'd0, busy} : 16'd0;

  miser16cpu_soc #(
    .IO_WRITE (1),
    .IO_READ  (IO_READ),
    .IO_WAIT  (IO_WAIT),
    .LOADER   (LOADER),
    .MUL      (MUL),
    .CODE_FILE(CODE_FILE),
    .DATA_FILE(DATA_FILE)
  ) soc (
    .clk     (clk),
    .rst     (rst),
    .io_addr (io_addr),
    .io_wdata(io_wdata),
    .io_we   (io_we),
    .io_re   (io_re),
    .io_rdata(io_rdata),
    .io_ready(io_ready),
    .ld_we   (ld_we),
    .ld_addr (ld_addr),
    .ld_data (ld_data)
  );

  always @(posedge clk) begin
    if (rst) led <= 16'd0;
    else if (io_we && io_addr == LED_PORT) led <= io_wdata;
  end

  // ---------------------------------------------------------------------------
  // UART transmitter, 8N1
  // ---------------------------------------------------------------------------
  // One start bit, eight data bits (LSB first), one stop bit. Shift in ones
  // to leave TX high between frames. Busy includes the entire stop bit.
  localparam DIV_BITS = DIV > 1 ? $clog2(DIV) : 1;
  reg [DIV_BITS-1:0] bit_clock;
  reg [3:0] bits_left;
  reg [9:0] frame;
  assign uart_tx = frame[0];

  always @(posedge clk) begin
    if (rst) begin
      busy  <= 1'b0;
      frame <= 10'h3ff;
    end else if (!busy) begin
      if (tx_write) begin
        frame     <= {1'b1, io_wdata[7:0], 1'b0};
        bits_left <= 4'd10;
        bit_clock <= 0;
        busy      <= 1'b1;
      end
    end else if (bit_clock == DIV - 1) begin
      bit_clock <= 0;
      frame     <= {1'b1, frame[9:1]};
      bits_left <= bits_left - 1'b1;
      if (bits_left == 4'd1) busy <= 1'b0;
    end else begin
      bit_clock <= bit_clock + 1'b1;
    end
  end
endmodule
`default_nettype wire
