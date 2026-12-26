// Miser 16 CPU v4: a tiny two-stack CPU shaped around FPGA primitives.
// Implements ISA 1.0 (approved Dec 25, 2026), specified in docs/ISA.md. Encodings that ISA.md reserves
// do something here but are not part of the ISA; the assembler (miser16asm.py) refuses them.
//
// 16-bit instructions, 16-bit datapath. One cycle per instruction unless I/O waits.
// A load is two instructions: "ld"/"lda" issues the read, the next instruction
// takes the word as Q. The top of the data stack (T) is the only datapath
// register. Everything else lives in block RAM outside this module:
//   - instruction memory: synchronous read, address = next PC (no fetch stage)
//   - data RAM, true dual port, synchronous read, write-first on both ports:
//       port 1 holds the data stack and only ever writes T
//       port 2 holds the return stack and serves loads/stores
// Invariants at the start of every cycle:
//   i_data  == instruction at pc
//   s_rdata == NOS (second item of the data stack)
//   m_rdata == top of return stack, or the loaded word right after a load issue
//
// The datapath is three LUT layers per bit on LUT6 parts:
//   L   = f(lsel[2:0], T[i], N[i], Q[i])   one LUT6: T, N, Q, and, or, xor, not
//   ADD = N +/- T                          one LUT + carry chain
//   T'  = 4:1 of {L, ADD, SHR, LIT}         one LUT6
`default_nettype none
module miser16cpu #(
  parameter PW        = 9,  // program counter width: 512 instructions = one M10K
  parameter AW        = 9,  // data RAM address width: 512 words = one M10K
  parameter SPW       = 5,  // data stack depth = 2**SPW
  parameter RPW       = 5,  // return stack depth = 2**RPW
  parameter HAS_A     = 1,  // address register A with @+, a! and jna
  parameter HAS_CARRY = 1,  // carry flag with +c and -c for multi-word math
  parameter IO_WRITE  = 1,  // stores with T[15] = 1 go to the I/O bus, not RAM
  parameter IO_READ   = 0,  // loads with T[15] = 1 read io_rdata
  parameter IO_WAIT   = 0,  // io_ready low stalls an I/O access
  parameter MUL       = 0,  // 1 enables 16x16 multiply (mul / mulh)
  parameter SEED      = 0   // unused; lets measure.py vary Yosys runs
) (
  input  wire          clk,
  input  wire          rst,
  // instruction memory
  output wire [PW-1:0] i_addr,
  input  wire [  15:0] i_data,
  // data RAM port 1: data stack
  output wire [AW-1:0] s_addr,
  output wire [  15:0] s_wdata,
  output wire          s_we,
  input  wire [  15:0] s_rdata,
  // data RAM port 2: return stack, loads and stores
  output wire [AW-1:0] m_addr,
  output wire [  15:0] m_wdata,
  output wire          m_we,
  input  wire [  15:0] m_rdata,
  // I/O bus (addresses 0x8000-0xFFFF; only the options you enable are used)
  output wire [  14:0] io_addr,
  output wire [  15:0] io_wdata,
  output wire          io_we,
  output wire          io_re,
  input  wire [  15:0] io_rdata,
  input  wire          io_ready
);

  localparam W = 16, RW = 16;
  reg [W-1:0] T;
  reg [PW-1:0] pc;
  reg [SPW-1:0] sp;
  reg [RPW-1:0] rsp;
  reg io_pend;  // previous instruction issued an I/O load
  reg [AW-1:0] A;  // address register (if HAS_A)

  // ---------------- decode ----------------
  wire [15:0] ir = i_data;
  wire is_lit = ir[15];  // 1iii iiii iiii iiii : push sext(imm15)
  wire is_br = ir[15:14] == 2'b00;  // 00bb tttt tttt tttt : 12-bit target
  wire is_jmp = is_br && ir[13:12] == 2'b00;
  wire is_jz = is_br && ir[13:12] == 2'b01;  // pop; jump if it was 0
  wire is_call = is_br && ir[13:12] == 2'b10;
  wire is_jna = is_br && ir[13:12] == 2'b11;  // jump if A != R

  wire is_alu = ir[15:14] == 2'b01;  // 01- ss lll r dd S L P N a
  wire [1:0] tsel = ir[12:11];  // 00 L, 01 ADD, 10 SHR, 11 FLAG
  wire [2:0] lfn = ir[10:8];
  wire ret = is_alu && ir[7];
  wire [1:0] dsp = ir[6:5];  // 00 -, 01 push T, 10 T over NOS, 11 pop

  wire sbit = is_alu && ir[4];
  wire lbit = is_alu && ir[3];
  wire st = sbit && !lbit;  // mem[T] <= NOS
  wire ld = lbit && !sbit;  // T <= mem[T or A], 2 cycles
  wire mul_iss = (MUL == 1) && sbit && lbit && ir[0];  // mul / mulh: P <= T * N
  wire aset = HAS_A && sbit && lbit && !((MUL == 1) && ir[0]);  // a!: A <= T
  wire amode = HAS_A && ir[0];  // load through A, then A <= A + 1
  wire rpop = is_alu && ir[2] && !((MUL == 1) && sbit && lbit && ir[0]);  // drop return stack
  wire rpush = is_alu && ir[1];  // push NOS onto return stack
  wire stall = 1'b0;  // loads are two instructions: issue, then use Q
  wire flag_op = is_alu && tsel == 2'b11;

  // ---------------- I/O ----------------
  wire io_sel = T[15];
  wire io_w = IO_WRITE && st && io_sel;  // store to I/O
  wire io_r = IO_READ && io_pend;  // instruction after an I/O load issue
  wire hold = IO_WAIT && (io_w || io_r) && !io_ready;  // wait state: freeze
  assign io_addr  = T[14:0];
  assign io_wdata = s_rdata[15:0];
  assign io_we    = !rst && io_w;
  assign io_re    = !rst && io_r;

  // L function select: 0 T, 1 N, 2 Q, 3 N&T, 4 N|T, 5 N^T, 6 ~T, 7 zero
  wire [2:0] lsel = (is_alu && !stall) ? (flag_op ? 3'd7 : lfn) : is_jz ? 3'd1 : 3'd0;
  // final select: 0 L, 1 ADD, 2 SHR, 3 LIT
  wire [1:0] fsel = is_lit ? 2'd3 : (is_alu && !stall && !flag_op) ? tsel : 2'd0;

  wire [W-1:0] N = s_rdata[W-1:0];
  reg [31:0] P;  // product register (MUL = 1), read through Q next instruction
  reg mul_pend, mul_hi;
  wire [W-1:0] Q = io_r ? io_rdata : ((MUL == 1) && mul_pend) ? (mul_hi ? P[31:16] : P[15:0]) : m_rdata[W-1:0];

  // ---------------- datapath ----------------
  wire sub = lfn[0];  // flag ops are encoded with lfn[0] = 1 (N-T)
  reg C;  // carry flag (if HAS_CARRY)
  wire cin = (HAS_CARRY && tsel == 2'b01 && lfn[1]) ? C : sub;  // +c, -c
  wire [W:0] sum = {1'b0, N} + {1'b0, T ^ {W{sub}}} + {{W{1'b0}}, cin};
  wire ult = !sum[W];
  wire slt = (N[W-1] ^ T[W-1]) ? N[W-1] : sum[W-1];
  wire tz = ~|T;
  reg flag;
  always @*
    case (lfn[2:1])
      2'd0:    flag = slt;  // N < T signed
      2'd1:    flag = ult;  // N < T unsigned
      2'd2:    flag = tz;  // T == 0
      default: flag = !tz;
    endcase

  wire [W-1:0] lit = {{(W > 15 ? W - 15 : 1) {ir[14]}}, ir[14:0]};
  wire shr_top = lfn[0] & T[W-1];  // arithmetic or logical

  wire [W-1:0] T_sl;
  genvar gi;
  generate
    for (gi = 0; gi < W; gi = gi + 1) begin : slice
      wire l;
      miser16_lfn u_l (
        .sel(lsel),
        .t  (T[gi]),
        .n  (N[gi]),
        .q  (Q[gi]),
        .o  (l)
      );
      miser16_fmux u_f (
        .sel(fsel),
        .l  (l),
        .a  (sum[gi]),
        .s  (gi == W - 1 ? shr_top : T[(gi+1)%W]),
        .k  (lit[gi]),
        .o  (T_sl[gi])
      );
    end
  endgenerate
  wire [W-1:0] T_next = {T_sl[W-1:1], (flag_op && !stall) ? flag : T_sl[0]};

  // ---------------- data stack: port 1 ----------------
  wire d_push = (is_lit) || (is_alu && dsp == 2'b01);
  wire d_pop = is_jz || (is_alu && dsp == 2'b11);
  wire d_replace = is_alu && dsp == 2'b10;
  // One adder increments, decrements or holds the stack pointer.
  wire [SPW-1:0] sp_next = sp + {{(SPW - 1) {d_pop && !hold}}, (d_push || d_pop) && !hold};
  assign s_addr  = {{(AW - SPW) {1'b1}}, sp_next};
  assign s_wdata = {{(RW - W) {1'b0}}, T};
  assign s_we    = !rst && !stall && !hold && (d_push || d_replace);

  // ---------------- return stack + memory: port 2 ----------------
  wire r_push = is_call || rpush;
  wire r_pop = ret || rpop;
  wire [RPW-1:0] rsp_next = rsp + {{(RPW - 1) {r_pop && !r_push && !hold}}, (r_push || r_pop) && !hold};
  wire [PW-1:0] pc_inc = pc + 1'b1;
  wire use_T_addr = st || (ld && !amode);
  wire use_A_addr = ld && amode;
  assign m_addr = use_T_addr ? T[AW-1:0] : use_A_addr ? A : {{(AW - RPW) {1'b0}}, rsp_next};
  assign m_we   = !rst && !stall && !hold && ((st && !(IO_WRITE && io_sel)) || r_push);
  wire [RW-1:0] n_ext = {{(RW - W) {1'b0}}, N};
  generate
    if (RW > PW) assign m_wdata = {n_ext[RW-1:PW], is_call ? pc_inc : n_ext[PW-1:0]};
    else assign m_wdata = is_call ? pc_inc : n_ext;
  endgenerate

  // ---------------- program counter ----------------
  wire a_ne_r = HAS_A && (A != m_rdata[AW-1:0]);
  wire take = is_jmp || is_call || (is_jz && tz) || (is_jna && a_ne_r);
  wire [PW-1:0] ret_addr = m_rdata[PW-1:0];
  wire [PW-1:0] pc_next = (stall || hold) ? pc : take ? ir[PW-1:0] : ret ? ret_addr : pc_inc;
  assign i_addr = rst ? {PW{1'b0}} : pc_next;

  always @(posedge clk) begin
    if (!hold) T <= T_next;
    if (HAS_CARRY && is_alu && !stall && !hold && tsel == 2'b01) C <= sum[W];
    if (rst) begin
      pc       <= 0;
      sp       <= 0;
      rsp      <= 0;
      io_pend  <= 1'b0;
      mul_pend <= 1'b0;
    end else begin
      pc  <= pc_next;
      sp  <= sp_next;
      rsp <= rsp_next;
      if (!hold) io_pend <= IO_READ && ld && !amode && io_sel;
      if (MUL == 1 && !hold) mul_pend <= mul_iss;
    end
    if (MUL == 1 && mul_iss && !hold) begin
      P      <= T * N;
      mul_hi <= ir[2];
    end
    if (HAS_A && !hold) begin
      if (aset) A <= T[AW-1:0];
      else if (ld && amode) A <= A + 1'b1;
    end
  end
endmodule
`default_nettype wire

// One LUT6 per bit: the logic function of T, N and Q picked by sel.
(* keep_hierarchy *)
module miser16_lfn (
  input  wire [2:0] sel,
  input  wire       t,
  input  wire       n,
  input  wire       q,
  output reg        o
);
  always @*
    case (sel)
      3'd0:    o = t;
      3'd1:    o = n;
      3'd2:    o = q;
      3'd3:    o = n & t;
      3'd4:    o = n | t;
      3'd5:    o = n ^ t;
      3'd6:    o = ~t;
      default: o = 1'b0;
    endcase
endmodule

// One LUT6 per bit: 4:1 choice of logic, add, shift-right and literal.
(* keep_hierarchy *)
module miser16_fmux (
  input  wire [1:0] sel,
  input  wire       l,
  input  wire       a,
  input  wire       s,
  input  wire       k,
  output reg        o
);
  always @*
    case (sel)
      2'd0:    o = l;
      2'd1:    o = a;
      2'd2:    o = s;
      default: o = k;
    endcase
endmodule
