// =============================================================================
// Miser 16 CPU  |  16-bit, two-stack FPGA processor  |  Core v1, ISA 1.0
// =============================================================================
// This file contains the entire CPU, including the ALU and stack pointer helpers.
// Connect a synchronous instruction memory and a true dual-port data RAM.
// Both data ports must be write-first. A write returns the new word on that
// port at the same clock edge. Use one clock of read latency on all ports.
//
// Each instruction reads the current operands and drives the NEXT addresses.
// At the rising edge the CPU updates its registers and the memories deliver
// the next instruction and operands. Even a taken branch needs just one clock.
//
// ISA notation used in the comments and in docs/ISA.md
//   T   stack_top      Top of the data stack, held in a register
//   N   stack_second   Next word down, supplied by data RAM port 1
//   R   m_rdata        Top of the return stack when port 2 serves that stack
//   Q   read_operand   Normally R, also carries load and multiply results
//   A   address_reg    Optional address register with post-increment
//   C   carry          Optional carry flag for multiword arithmetic
//
// The assembler checks reserved encodings and operand hazards. The core
// assumes a legal instruction stream and spends no logic trapping violations.

`default_nettype none
module miser16cpu #(
  parameter PW        = 9,  // program counter width (9 to 12 bits, 512 instructions by default)
  parameter AW        = 9,  // data RAM address width (9 to 16 bits, 512 words by default)
  parameter SPW       = 5,  // data stack depth = 2**SPW
  parameter RPW       = 5,  // return stack depth = 2**RPW
  parameter HAS_A     = 1,  // address register A with @+, a! and jna
  parameter HAS_CARRY = 1,  // carry flag with +c and -c for multi-word math
  parameter IO_WRITE  = 1,  // stores with T[15] = 1 go to the I/O bus
  parameter IO_READ   = 0,  // ld with T[15] = 1 reads io_rdata
  parameter IO_WAIT   = 0,  // io_ready low stalls an I/O access
  parameter MUL       = 0,  // 1 enables 16x16 multiply (mul / mulh)
  parameter SEED      = 0   // retained for synthesis experiments, no hardware effect
) (
  input wire clk,
  input wire rst,  // active high, sampled on the rising edge

  // Instruction memory
  output wire [PW-1:0] i_addr,
  input  wire [  15:0] i_data,

  // Data RAM port 1 (data stack)
  output wire [AW-1:0] s_addr,
  output wire [  15:0] s_wdata,
  output wire          s_we,
  input  wire [  15:0] s_rdata,

  // Data RAM port 2 (return stack, loads and stores)
  output wire [AW-1:0] m_addr,
  output wire [  15:0] m_wdata,
  output wire          m_we,
  input  wire [  15:0] m_rdata,

  // I/O bus (addresses 0x8000-0xFFFF when enabled)
  output wire [14:0] io_addr,
  output wire [15:0] io_wdata,
  output wire        io_we,
  output wire        io_re,
  input  wire [15:0] io_rdata,
  input  wire        io_ready
);

  // ---------------------------------------------------------------------------
  // Core registers and stack pointers
  // ---------------------------------------------------------------------------
  // The pointers index circular regions of data RAM. sp points to N because
  // T lives here in the core. rsp points directly to R in RAM.
  localparam WORD_BITS = 16, RAM_BITS = 16;
  reg [WORD_BITS-1:0] stack_top;
  reg [PW-1:0] pc;
  reg [SPW-1:0] sp;
  reg [RPW-1:0] rsp;
  reg io_read_pending;
  reg [AW-1:0] address_reg;

  // A increments on lda. A bit toggles when all lower bits are ones.
  // These short AND terms can share LUTs with the load-from-T mux.
  wire [AW-1:0] address_plus_one;
  assign address_plus_one[0] = ~address_reg[0];
  genvar address_bit;
  generate
    for (address_bit = 1; address_bit < AW; address_bit = address_bit + 1) begin : increment_address
      assign address_plus_one[address_bit] = address_reg[address_bit] ^ (&address_reg[address_bit-1:0]);
    end
  endgenerate

  // ---------------------------------------------------------------------------
  // Instruction decode
  // ---------------------------------------------------------------------------
  //   1iii iiii iiii iiii        Push a signed 15-bit literal
  //   00bb tttt tttt tttt        Branch to a 12-bit target
  //   01z ss lll r dd S L P N a  ALU with stack and memory controls (z = 0)
  //
  // For example, XOR (16'h4560) selects logic (ss=00), XOR (lll=101) and
  // pop (dd=11). The result replaces T as the stack drops the consumed N.
  wire [15:0] instruction = i_data;
  wire is_literal = instruction[15];
  wire is_branch = instruction[15:14] == 2'b00;
  wire is_jmp = is_branch && instruction[13:12] == 2'b00;
  wire is_jz = is_branch && instruction[13:12] == 2'b01;  // always pop, jump if old T was zero
  wire is_call = is_branch && instruction[13:12] == 2'b10;
  wire is_jna = is_branch && instruction[13:12] == 2'b11;  // jump if A != R

  wire is_alu = instruction[15:14] == 2'b01;
  wire [1:0] alu_group = instruction[12:11];  // 00 logic, 01 add, 10 shift right, 11 compare
  wire [2:0] alu_function = instruction[10:8];  // meaning depends on the group
  wire is_return = is_alu && instruction[7];
  wire [1:0] stack_action = instruction[6:5];  // 00 hold, 01 push T, 10 overwrite N with T, 11 pop

  // S and L together encode a! or multiply. For mul/mulh, bit 2 selects
  // the low/high product half and loses its usual return-stack pop meaning.
  wire store_bit = is_alu && instruction[4];
  wire load_bit = is_alu && instruction[3];
  wire is_store = store_bit && !load_bit;  // store N at address T
  wire is_load = load_bit && !store_bit;  // issue a read for the next instruction's Q
  wire mul_issue = (MUL == 1) && store_bit && load_bit && instruction[0];
  wire set_address = HAS_A && store_bit && load_bit && !((MUL == 1) && instruction[0]);
  wire address_mode = HAS_A && instruction[0];  // lda reads through A and increments it
  wire pop_return_bit = is_alu && instruction[2] && !((MUL == 1) && store_bit && load_bit && instruction[0]);
  wire push_return_bit = is_alu && instruction[1];  // push N onto the return stack
  wire stall = 1'b0;  // issuing a RAM load never stalls the CPU
  wire is_compare = is_alu && alu_group == 2'b11;

  // ---------------------------------------------------------------------------
  // I/O requests and wait states
  // ---------------------------------------------------------------------------
  // A store requests I/O immediately. An I/O load leaves its address in T,
  // then asserts io_re while the following instruction uses the reply.
  // During a wait the request stays asserted. The CPU holds its state and
  // suppresses RAM writes until the device accepts the transfer.
  wire io_selected = stack_top[15];
  wire io_write = IO_WRITE && is_store && io_selected;
  wire io_read = IO_READ && io_read_pending;
  wire hold = IO_WAIT && (io_write || io_read) && !io_ready;
  assign io_addr  = stack_top[14:0];
  assign io_wdata = s_rdata[15:0];
  assign io_we    = !rst && io_write;
  assign io_re    = !rst && io_read;

  // ---------------------------------------------------------------------------
  // Shared ALU controls and operands
  // ---------------------------------------------------------------------------
  // Decode once for all 16 bits. A branch passes T through, except jz,
  // which selects N to pop the condition. Comparisons select zero here
  // and insert their Boolean result in bit 0 after the result mux.
  //
  // Translate the ISA codes once. Internally, bit 2 selects between two
  // groups of four functions. Only the first group needs Q and only the
  // second needs N. See miser16_logic_function below for the bit slice.
  reg [2:0] logic_select;
  always @* begin
    if (!is_alu || stall) logic_select = is_jz ? 3'b100 : 3'b000;
    else if (is_compare) logic_select = 3'b011;
    else begin
      case (alu_function)
        3'd0:    logic_select = 3'b000;  // T
        3'd1:    logic_select = 3'b100;  // N
        3'd2:    logic_select = 3'b001;  // Q
        3'd3:    logic_select = 3'b110;  // N & T
        3'd4:    logic_select = 3'b111;  // N | T
        3'd5:    logic_select = 3'b101;  // N ^ T
        3'd6:    logic_select = 3'b010;  // ~T
        default: logic_select = 3'b011;  // zero
      endcase
    end
  end
  wire [1:0] result_select = is_literal ? 2'd3 : (is_alu && !stall && !is_compare) ? alu_group : 2'd0;

  // Q usually comes from port 2. After ld/lda it carries the loaded word.
  // For example, the assembler expands @ into ld (issue) then qr (T = Q).
  // With IO_READ or MUL disabled, synthesis removes the corresponding path.
  wire [WORD_BITS-1:0] stack_second = s_rdata[WORD_BITS-1:0];
  reg [31:0] product;
  reg mul_pending, mul_high;
  wire [WORD_BITS-1:0] read_operand = io_read ? io_rdata : ((MUL == 1) && mul_pending) ?
      (mul_high ? product[31:16] : product[15:0]) : m_rdata[WORD_BITS-1:0];

  // ---------------------------------------------------------------------------
  // Arithmetic and comparisons
  // ---------------------------------------------------------------------------
  // N - T uses N + ~T + 1, so a carry means no borrow. The +c and -c
  // instructions feed the saved carry back into the same 16-bit adder.
  wire subtract = alu_function[0];  // also set for every comparison
  reg carry;
  wire carry_in = (HAS_CARRY && alu_group == 2'b01 && alu_function[1]) ? carry : subtract;
  wire carry_out;
  wire [WORD_BITS-1:0] sum;
  miser16_add arithmetic (
    .second   (stack_second),
    .top      (stack_top),
    .subtract (subtract),
    .carry_in (carry_in),
    .sum      (sum),
    .carry_out(carry_out)
  );

  // For signed comparisons with opposite signs, the negative operand is
  // smaller. Using the sign of N - T would give the wrong answer on overflow.
  wire unsigned_less = !carry_out;
  wire signed_less = (stack_second[WORD_BITS-1] ^ stack_top[WORD_BITS-1]) ? stack_second[WORD_BITS-1] :
      sum[WORD_BITS-1];
  wire top_is_zero = ~|stack_top;
  reg compare_flag;
  always @*
    case (alu_function[2:1])
      2'd0:    compare_flag = signed_less;  // N < T signed
      2'd1:    compare_flag = unsigned_less;  // N < T unsigned
      2'd2:    compare_flag = top_is_zero;  // T == 0
      default: compare_flag = !top_is_zero;
    endcase

  // ---------------------------------------------------------------------------
  // Parallel ALU bit slices
  // ---------------------------------------------------------------------------
  // A literal copies bit 14 into bit 15. A right shift fills bit 15 with
  // zero for a logical shift or the old sign bit for an arithmetic shift.
  wire [WORD_BITS-1:0] literal = {{(WORD_BITS > 15 ? WORD_BITS - 15 : 1) {instruction[14]}}, instruction[14:0]};
  wire shift_fill = alu_function[0] & stack_top[WORD_BITS-1];

  // Before simulation or synthesis, Verilog expands this generate loop
  // into slice[0] through slice[15]. All 16 copies work in parallel. Each
  // has a private logic_bit and drives one result bit. They share one adder.
  //
  //   T, N, Q bits --> logic function --+
  //   sum bit --------------------------+--> result mux --> slice_result[bit_index]
  //   shift bit ------------------------+
  //   literal bit ----------------------+
  //
  // bit_index is a constant in each copy. For a right shift, slice[0] takes
  // T[1] and slice[15] takes shift_fill. The modulo keeps the unused index
  // in range in the last slice. All shift connections are fixed wires.
  wire [WORD_BITS-1:0] slice_result;
  genvar bit_index;
  generate
    for (bit_index = 0; bit_index < WORD_BITS; bit_index = bit_index + 1) begin : slice
      wire logic_bit;
      miser16_logic_function u_logic (
        .select_code(logic_select),
        .top_bit    (stack_top[bit_index]),
        .second_bit (stack_second[bit_index]),
        .read_bit   (read_operand[bit_index]),
        .out        (logic_bit)
      );

      miser16_result_mux u_result (
        .select_code(result_select),
        .logic_bit  (logic_bit),
        .sum_bit    (sum[bit_index]),
        .shift_bit  (bit_index == WORD_BITS - 1 ? shift_fill : stack_top[(bit_index+1)%WORD_BITS]),
        .literal_bit(literal[bit_index]),
        .out        (slice_result[bit_index])
      );
    end
  endgenerate

  // A comparison returns the 16-bit value 0 or 1. The upper bits are
  // already zero, so only the low bit needs a separate selection.
  wire [WORD_BITS-1:0] next_stack_top = {
    slice_result[WORD_BITS-1:1], (is_compare && !stall) ? compare_flag : slice_result[0]
  };

  // ---------------------------------------------------------------------------
  // Data RAM port 1  |  Data stack
  // ---------------------------------------------------------------------------
  // The high address bits are all ones, placing this stack at the top of RAM.
  // A push writes old T at sp+1. Write-first RAM makes that word the next N.
  // A pop reads sp-1. A swap writes T over N without moving the pointer.
  wire data_push = (is_literal) || (is_alu && stack_action == 2'b01);
  wire data_pop = is_jz || (is_alu && stack_action == 2'b11);
  wire data_replace = is_alu && stack_action == 2'b10;

  // Holding both controls low keeps the same RAM address during a wait.
  wire [SPW-1:0] sp_next;
  miser16_pointer #(
    .WIDTH(SPW)
  ) sp_step (
    .pointer(sp),
    .push   (data_push && !hold),
    .pop    (data_pop && !hold),
    .result (sp_next)
  );
  assign s_addr  = {{(AW - SPW) {1'b1}}, sp_next};
  assign s_wdata = {{(RAM_BITS - WORD_BITS) {1'b0}}, stack_top};
  assign s_we    = !rst && !stall && !hold && (data_push || data_replace);

  // ---------------------------------------------------------------------------
  // Data RAM port 2  |  Return stack, loads and stores
  // ---------------------------------------------------------------------------
  // The return stack starts at address zero. Normally port 2 fetches the
  // next R. A load or store borrows the port for one cycle, using T or A.
  // The ISA forbids return and jna immediately after a load, store or
  // multiply. After a store the next instruction must also avoid reading Q.
  wire return_push = is_call || push_return_bit;
  wire return_pop = is_return || pop_return_bit;
  // A push takes priority if a return and a push coincide.
  wire [RPW-1:0] rsp_next;
  miser16_pointer #(
    .WIDTH(RPW)
  ) rsp_step (
    .pointer(rsp),
    .push   (return_push && !hold),
    .pop    ((return_pop && !return_push) && !hold),
    .result (rsp_next)
  );

  // PC + 1 toggles bit zero on every step. The old low bit is the carry
  // into the upper bits. With PW = 9 the increment fits two CARRY4s.
  wire [PW-1:0] sequential_pc = {pc[PW-1:1] + pc[0], ~pc[0]};
  wire use_top_address = is_store || (is_load && !address_mode);
  wire load_from_address_reg = is_load && address_mode;
  assign m_addr = use_top_address ? stack_top[AW-1:0] :
      load_from_address_reg ? address_reg : {{(AW - RPW) {1'b0}}, rsp_next};
  assign m_we = !rst && !stall && !hold && ((is_store && !(IO_WRITE && io_selected)) || return_push);

  // This generate-if selects one wiring layout at elaboration, when the
  // widths are known. At run time is_call chooses the data source.
  // Stores and n>r write N, while calls save PC + 1.
  //
  // With PW = 9, a return reads only bits [8:0]. Wiring [15:9] directly
  // to N saves seven muxes. Software must ignore those upper bits on a call.
  // All ISA 1.0 PC widths use this layout. The else branch avoids an empty
  // bit range if the PC ever grows to a full RAM word.
  wire [RAM_BITS-1:0] store_data = {{(RAM_BITS - WORD_BITS) {1'b0}}, stack_second};
  generate
    if (RAM_BITS > PW) assign m_wdata = {store_data[RAM_BITS-1:PW], is_call ? sequential_pc : store_data[PW-1:0]};
    else assign m_wdata = is_call ? sequential_pc : store_data;
  endgenerate

  // ---------------------------------------------------------------------------
  // Next instruction address
  // ---------------------------------------------------------------------------
  // Drive the instruction memory directly from pc_next. A return can use
  // the current R as its target while port 2 fetches the previous stack entry.
  wire address_differs = HAS_A && (address_reg != m_rdata[AW-1:0]);
  wire branch_taken = is_jmp || is_call || (is_jz && top_is_zero) || (is_jna && address_differs);
  wire [PW-1:0] return_address = m_rdata[PW-1:0];
  // Share the selector across all PC bits. Include reset in the selection
  // so the instruction address needs no separate row of reset gates.
  (* keep *) wire [1:0] pc_source;
  assign pc_source = rst ? 2'd3 : branch_taken ? 2'd1 : is_return ? 2'd2 : 2'd0;
  wire [PW-1:0] selected_pc = pc_source[1] ?
      (pc_source[0] ? {PW{1'b0}} : return_address) : (pc_source[0] ? instruction[PW-1:0] : sequential_pc);
  wire [PW-1:0] pc_next = ((stall || hold) && !rst) ? pc : selected_pc;
  assign i_addr = pc_next;

  // ---------------------------------------------------------------------------
  // Rising edge  |  Commit the instruction
  // ---------------------------------------------------------------------------
  // Reset fetches address zero, clears the pointers and cancels pending
  // results. T, A, C and the product have no defined reset value. The reset
  // gates on the output ports suppress writes and I/O during reset.
  always @(posedge clk) begin
    if (!hold) stack_top <= next_stack_top;
    if (HAS_CARRY && is_alu && !stall && !hold && alu_group == 2'b01) carry <= carry_out;

    if (rst) begin
      pc              <= 0;
      sp              <= 0;
      rsp             <= 0;
      io_read_pending <= 1'b0;
      mul_pending     <= 1'b0;
    end else begin
      pc  <= pc_next;
      sp  <= sp_next;
      rsp <= rsp_next;

      // Keep the pending result available across any I/O wait cycles.
      if (!hold) io_read_pending <= IO_READ && is_load && !address_mode && io_selected;
      if (MUL == 1 && !hold) mul_pending <= mul_issue;
    end

    if (MUL == 1 && mul_issue && !hold) begin
      product  <= stack_top * stack_second;
      mul_high <= instruction[2];
    end

    // lda used the old A on port 2. Advance A for the next access.
    if (HAS_A && !hold) begin
      if (set_address) address_reg <= stack_top[AW-1:0];
      else if (is_load && address_mode) address_reg <= address_plus_one;
    end
  end
endmodule
`default_nettype wire

// =============================================================================
// One-bit logic function (LFN)
// =============================================================================
// LFN means "logic function". select_code is the internal code from
// the decoder. Each group below uses two data inputs and two select bits.
// A LUT4 FPGA can use one LUT per group and one to choose between them.
// A LUT6 FPGA can fit the entire function in a single LUT. keep_hierarchy
// keeps the shared instruction decoder outside all 16 copies.
(* keep_hierarchy *)
module miser16_logic_function (
  input  wire [2:0] select_code,
  input  wire       top_bit,
  input  wire       second_bit,
  input  wire       read_bit,
  output wire       out
);
  wire with_second = select_code[1] ? (select_code[0] ? (second_bit | top_bit) : (second_bit & top_bit)) :
      (select_code[0] ? (second_bit ^ top_bit) : second_bit);
  wire with_read = select_code[1] ? (select_code[0] ? 1'b0 : ~top_bit) : (select_code[0] ? read_bit : top_bit);
  assign out = select_code[2] ? with_second : with_read;
endmodule

// =============================================================================
// One-bit result multiplexer (FMUX)
// =============================================================================
// The final multiplexer chooses the source of one bit of the new T.
// Four data bits plus two select bits fit in another LUT6. The logic
// function and the adder run in parallel ahead of this choice.
(* keep_hierarchy *)
module miser16_result_mux (
  input  wire [1:0] select_code,
  input  wire       logic_bit,
  input  wire       sum_bit,
  input  wire       shift_bit,
  input  wire       literal_bit,
  output reg        out
);
  always @*
    case (select_code)
      2'd0:    out = logic_bit;
      2'd1:    out = sum_bit;
      2'd2:    out = shift_bit;
      default: out = literal_bit;
    endcase
endmodule

// =============================================================================
// Add and subtract
// =============================================================================
// Keep the XOR inside the adder so synthesis can combine it with the
// carry chain's propagate logic even when N comes straight from RAM.
(* keep_hierarchy *)
module miser16_add (
  input  wire [15:0] second,
  input  wire [15:0] top,
  input  wire        subtract,
  input  wire        carry_in,
  output wire [15:0] sum,
  output wire        carry_out
);
  wire [15:0] addend = top ^ {16{subtract}};
  assign sum       = second + addend + carry_in;

  // Equal high bits force the carry out to that bit. Opposite high bits
  // pass the incoming carry through and invert it in the sum. Recovering
  // the carry here avoids extending the adder to a seventeenth bit.
  assign carry_out = (second[15] == addend[15]) ? second[15] : ~sum[15];
endmodule

// =============================================================================
// Circular stack pointer
// =============================================================================
// Bit zero toggles on either move. On a push, carry through trailing ones.
// On a pop, borrow through trailing zeros. The generate loop stops at the
// top bit, so the pointer wraps in both directions. Only one direction is
// active at a time. Both low means hold.
(* keep_hierarchy *)
module miser16_pointer #(
  parameter WIDTH = 5
) (
  input  wire [WIDTH-1:0] pointer,
  input  wire             push,
  input  wire             pop,
  output wire [WIDTH-1:0] result
);
  wire [WIDTH-1:0] toggle;
  assign toggle[0] = push || pop;
  genvar position;
  generate
    for (position = 1; position < WIDTH; position = position + 1) begin : step
      assign toggle[position] = toggle[position-1] && (pointer[position-1] == push);
    end
  endgenerate
  assign result = pointer ^ toggle;
endmodule
