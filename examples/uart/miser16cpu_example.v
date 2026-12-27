// Miser 16 CPU example SoC with 512 words of each RAM by default.
// DIV is the number of system clocks per serial bit. Use a positive integer.
// The default is short for simulation. Set it to round(clock_hz / baud) on a board.
`default_nettype none
module miser16cpu_example #(
  parameter IO_READ       = 1,
  parameter IO_WAIT       = 1,
  parameter LOADER        = 0,
  parameter MUL           = 0,
  parameter DIV           = 8,
  parameter CODE_FILE     = "",
  parameter DATA_FILE     = "",
  parameter ENABLE_RX     = 0,   // optional blocking receive register, requires IO_READ and IO_WAIT
  parameter PW            = 9,
  parameter AW            = 9,
  parameter SPW           = 5,
  parameter RPW           = 5,
  parameter HAS_A         = 1,
  parameter HAS_CARRY     = 1,
  parameter CYCLE_COUNTER = 0    // optional compiler test ports, omitted from the FPGA demos
) (
  input  wire          clk,
  input  wire          rst,
  output reg  [  15:0] led,
  output wire          uart_tx,
  input  wire          ld_we,
  input  wire [PW-1:0] ld_addr,
  input  wire [  15:0] ld_data,
  input  wire          uart_rx
);

  // ---------------------------------------------------------------------------
  // I/O registers
  // ---------------------------------------------------------------------------
  // The CPU uses bit 15 to select I/O. The bus carries the remaining 15 bits.
  localparam [14:0] LED_PORT = 15'h4000;  // 0xC000, write the LED pattern
  localparam [14:0] TX_PORT = 15'h4001;  // 0xC001, write a byte
  localparam [14:0] STATUS_PORT = 15'h4002;  // 0xC002, read busy in bit 0
  localparam [14:0] RX_PORT = 15'h4003;  // 0xC003, read and consume one byte
  wire [14:0] io_addr;
  wire [15:0] io_wdata;
  wire io_we;
  wire io_re;
  wire tx_write = io_we && io_addr == TX_PORT;

  // The CPU can wait for TX space or for an RX byte. In a TX-only build
  // with IO_WAIT off, software must poll STATUS_PORT before writing.
  reg busy;
  wire io_ready;
  wire [15:0] io_rdata;
  wire [15:0] status;
  wire [15:0] tx_status = (io_re && io_addr == STATUS_PORT) ? {15'd0, busy} : 16'd0;

  // Match the compiler's cycle ports when requested. A low-word read
  // snapshots the high word so a rollover between reads cannot tear it.
  generate
    if (CYCLE_COUNTER) begin : timer
      reg [31:0] cycles;
      reg [15:0] high_word;
      always @(posedge clk) begin
        if (rst) begin
          cycles    <= 0;
          high_word <= 0;
        end else begin
          cycles <= cycles + 1'b1;
          if (io_re && io_addr == 15'h4010) high_word <= cycles[31:16];
        end
      end
      assign status = (io_re && io_addr == 15'h4010) ?
          cycles[15:0] : (io_re && io_addr == 15'h4011) ? high_word : tx_status;
    end else begin : no_timer
      assign status = tx_status;
    end
  endgenerate

  miser16cpu_soc #(
    .PW       (PW),
    .AW       (AW),
    .SPW      (SPW),
    .RPW      (RPW),
    .HAS_A    (HAS_A),
    .HAS_CARRY(HAS_CARRY),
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

  // ---------------------------------------------------------------------------
  // Optional 8N1 receiver. DIV must be at least 4 for mid-bit sampling.
  // ---------------------------------------------------------------------------
  // Synchronize the input, check the start bit halfway through, then sample
  // every DIV clocks. Keep the completed byte stable until software reads it.
  generate
    if (ENABLE_RX) begin : receiver
      reg rx_valid;
      reg [7:0] rx_byte;
      wire rx_read = io_re && io_addr == RX_PORT;
      assign io_ready = !(tx_write && busy) && !(rx_read && !rx_valid);
      assign io_rdata = rx_read ? {8'd0, rx_byte} : status;

      reg rx_meta, rx_sync;
      reg [DIV_BITS-1:0] ticks;
      reg [3:0] phase;  // 0 idle, 1 start, 2..9 data, 10 stop, 11 break
      reg [7:0] shift;
      always @(posedge clk) begin
        rx_meta <= uart_rx;
        rx_sync <= rx_meta;
        if (rst) begin
          phase    <= 0;
          rx_valid <= 0;
        end else begin
          if (rx_read) rx_valid <= 0;
          if (phase == 0) begin
            if (!rx_sync) begin
              ticks <= DIV / 2 - 1;
              phase <= 1;
            end
          end else if (phase == 11) begin
            // A sustained low level is a break. Wait for idle before rearming.
            if (rx_sync) phase <= 0;
          end else if (ticks != 0) begin
            ticks <= ticks - 1'b1;
          end else begin
            ticks <= DIV - 1;
            phase <= phase + 1'b1;
            case (phase)
              1:       if (rx_sync) phase <= 0;  // short low pulse
              10: begin
                phase <= rx_sync ? 0 : 11;
                // Reject a bad stop bit. On overrun, keep the unread byte.
                if (rx_sync && (!rx_valid || rx_read)) begin
                  rx_byte  <= shift;
                  rx_valid <= 1;
                end
              end
              default: shift <= {rx_sync, shift[7:1]};
            endcase
          end
        end
      end
    end else begin : transmit_only
      assign io_ready = !(tx_write && busy);
      assign io_rdata = status;
    end
  endgenerate
endmodule
`default_nettype wire
