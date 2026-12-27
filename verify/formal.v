// Bounded checks against ISA 1.0. The reduced instance has 16 data
// words, four entries per stack and no multiplier. A free input supplies
// each instruction, subject to the assumptions below. WITH_IO enables
// the I/O ports and allows the solver to insert arbitrary wait states.
`default_nettype none
module formal_top #(
  parameter WITH_IO = 0
) (
  input wire        clk,
  input wire [15:0] instr,
  input wire        rst_in,
  input wire        io_ready_in,
  input wire [15:0] io_rdata_in
);
  localparam PW = 4, AW = 4, SPW = 2, RPW = 2;
  // ---------------- reset: high in cycle 0, free afterwards ----------------
  reg init = 1'b1;
  always @(posedge clk) init <= 1'b0;
  wire rst = init | rst_in;

  // ---------------- the core and its memories ----------------
  wire [PW-1:0] i_addr;
  wire [AW-1:0] s_addr, m_addr;
  wire [15:0] s_wdata, m_wdata;
  wire s_we, m_we;
  reg [15:0] i_data, s_rdata, m_rdata;
  reg [15:0] mem[0:15];
  wire [14:0] io_addr;
  wire [15:0] io_wdata;
  wire io_we, io_re;
  miser16cpu #(
    .PW       (PW),
    .AW       (AW),
    .SPW      (SPW),
    .RPW      (RPW),
    .HAS_A    (1),
    .HAS_CARRY(1),
    .IO_WRITE (WITH_IO),
    .IO_READ  (WITH_IO),
    .IO_WAIT  (WITH_IO),
    .MUL      (0)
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
    .io_rdata(io_rdata_in),
    .io_ready(io_ready_in)
  );
  always @(posedge clk) begin
    i_data <= (hold && !rst) ? i_data : instr;  // a held instruction is fetched again (i_addr = PC)
    if (s_we) mem[s_addr] <= s_wdata;
    if (m_we) mem[m_addr] <= m_wdata;
    s_rdata <= s_we ? s_wdata : mem[s_addr];
    m_rdata <= m_we ? m_wdata : mem[m_addr];
  end

  // ---------------- decode of the current instruction (ISA.md section 2) ----------------
  wire [15:0] ir = i_data;
  wire lit = ir[15], br = ir[15:14] == 2'b00, alu = ir[15:14] == 2'b01;
  wire [1:0] bb = ir[13:12], ss = ir[12:11], dd = ir[6:5];
  wire [2:0] lll = ir[10:8];
  wire r = ir[7], S = ir[4], L = ir[3], P = ir[2], Nb = ir[1], a = ir[0];
  wire is_st = alu && S && !L, is_ld = alu && !S && L && !a, is_lda = alu && !S && L && a, is_aset = alu && S && L;

  function legal(input [15:0] i);
    reg [1:0] s_;
    reg [2:0] l_;
    begin
      s_ = i[12:11];
      l_ = i[10:8];
      if (i[15]) legal = 1'b1;
      else if (i[15:14] == 2'b00) legal = i[11:PW] == 0;
      else if (i[13]) legal = 1'b0;
      else if (s_ == 2'd1 && l_[2]) legal = 1'b0;
      else if (s_ == 2'd2 && l_[2:1] != 0) legal = 1'b0;
      else if (s_ == 2'd3 && !l_[0]) legal = 1'b0;
      else
        case (i[4:3])
          2'b00:   legal = !i[0] && (i[7] + i[2] + i[1] <= 1);
          2'b10:   legal = !i[0] && !i[7] && !i[1] && !(s_ == 0 && l_ == 3'd2);
          2'b01:   legal = !i[7] && !i[1] && (i[0] || (s_ == 0 && l_ == 0));
          default: legal = !i[0] && !i[2] && (i[7] + i[1] <= 1);  // a! (MUL = 0 here)
        endcase
    end
  endfunction

  // ---------------- the reference state ----------------
  reg [PW-1:0] pc_s;
  reg [SPW-1:0] sp_s;
  reg [RPW-1:0] rsp_s;
  reg [15:0] T_s;
  reg C_s;
  reg [AW-1:0] A_s;
  reg tv, cv, av;  // T, C and A known (they are undefined after reset)
  reg fresh;  // first instruction after reset
  reg [1:0] prev;  // 0 none, 1 store, 2 load issue, 3 I/O read issue
  reg stale;  // the last cycle was a held store: port 2 shows the store address's word
  reg [15:0] ldval;  // word the previous load issue read
  wire [SPW-1:0] spm1 = sp_s - 1'b1, spp1 = sp_s + 1'b1;
  wire [RPW-1:0] rspm1 = rsp_s - 1'b1, rspp1 = rsp_s + 1'b1;
  wire [AW-1:0] DS = {
    {(AW - SPW) {1'b1}}, sp_s
  }, DS1 = {
    {(AW - SPW) {1'b1}}, spp1
  }, DSm1 = {
    {(AW - SPW) {1'b1}}, spm1
  };
  wire [AW-1:0] RS = {
    {(AW - RPW) {1'b0}}, rsp_s
  }, RS1 = {
    {(AW - RPW) {1'b0}}, rspp1
  }, RSm1 = {
    {(AW - RPW) {1'b0}}, rspm1
  };
  wire [15:0] N = mem[DS], R = mem[RS];
  wire [15:0] Q = prev == 2'd3 ? io_rdata_in : prev == 2'd2 ? ldval : R;
  wire in_data = !T_s[15] && T_s[AW-1:0] >= 4 && T_s[AW-1:0] < 12 && T_s[14:AW] == 0;

  // ---------------- assumptions: legal programs (ISA.md 2.5, 2.6, 1.2) ----------------
  wire uses_r = (br && bb == 2'b11) || (alu && r);
  wire reads_q = alu && ss == 0 && lll == 3'd2;
  always @*
    if (!rst) begin
      assume (legal(ir));
      if (prev == 2'd1) assume (!uses_r && !reads_q);
      if (prev >= 2'd2) assume (!uses_r);
      if (is_st || is_ld) assume (tv && (in_data || (WITH_IO && T_s[15])));
      if (is_lda) assume (av && A_s >= 4 && A_s < 12);
      if (alu && r) assume (!fresh);
      if (br && bb == 2'b01) assume (tv);
      if (br && bb == 2'b11) assume (av && !fresh);
    end

  // ---------------- next reference state, from ISA.md ----------------
  reg [15:0] T_n;
  reg C_n, tv_n, cv_n;
  reg [16:0] sum;
  always @* begin
    T_n  = T_s;
    C_n  = C_s;
    tv_n = tv;
    cv_n = cv;
    sum  = 17'd0;
    if (lit) begin
      T_n  = {ir[14], ir[14:0]};
      tv_n = 1'b1;
    end else if (br && bb == 2'b01) begin
      T_n  = N;
      tv_n = !fresh;
    end else if (alu) begin
      case (ss)
        2'd0:
        case (lll)
          3'd0:    T_n = T_s;
          3'd1:    T_n = N;
          3'd2:    T_n = Q;
          3'd3:    T_n = N & T_s;
          3'd4:    T_n = N | T_s;
          3'd5:    T_n = N ^ T_s;
          3'd6:    T_n = ~T_s;
          default: T_n = 16'd0;
        endcase
        2'd1: begin
          sum  = {1'b0, N} + {1'b0, lll[0] ? ~T_s : T_s} + (lll[1] ? {16'd0, C_s} : {16'd0, lll[0]});
          T_n  = sum[15:0];
          C_n  = sum[16];
          cv_n = tv && !fresh && (cv || !lll[1]);
        end
        2'd2: T_n = {lll[0] & T_s[15], T_s[15:1]};
        default:
        case (lll)
          3'd1:    T_n = {15'd0, $signed(N) < $signed(T_s)};
          3'd3:    T_n = {15'd0, N < T_s};
          3'd5:    T_n = {15'd0, T_s == 16'd0};
          default: T_n = {15'd0, T_s != 16'd0};
        endcase
      endcase
      // which operands the new T depends on
      if (ss == 0 && (lll == 3'd1 || lll == 3'd2)) tv_n = !fresh;
      else if (ss == 0 && lll == 3'd7) tv_n = 1'b1;
      else if (ss == 0 && (lll == 3'd0 || lll == 3'd6)) tv_n = tv;
      else if (ss == 2 || (ss == 3 && lll[2])) tv_n = tv;
      else if (ss == 1 && lll[1]) tv_n = tv && !fresh && cv;
      else tv_n = tv && !fresh;
    end
  end

  // expected writes this cycle
  wire push = lit || (alu && dd == 2'b01);
  wire repl = alu && dd == 2'b10;
  wire pop = (br && bb == 2'b01) || (alu && dd == 2'b11);
  wire call = br && bb == 2'b10;
  wire rpush = alu && Nb;
  wire rpop = (alu && r) || (alu && P && !(S && L));
  wire take = (br && bb == 2'b00) || call || (br && bb == 2'b01 && T_s == 0) ||
      (br && bb == 2'b11 && A_s != R[AW-1:0]);
  wire [PW-1:0] pc_n = take ? ir[PW-1:0] : (alu && r) ? R[PW-1:0] : pc_s + 1'b1;

  wire io_st = WITH_IO && is_st && T_s[15];
  wire hold = (io_st || prev == 2'd3) && !io_ready_in;
  wire chk = !rst && !init;
  wire c_N = fresh || s_rdata == N;  // port 1 returns NOS
  wire c_R = fresh || stale || prev != 2'd0 || m_rdata == R;  // port 2 returns R
  wire c_L = fresh || stale || prev != 2'd2 || m_rdata == ldval;  // ... or the loaded word
  wire c_T = !tv || s_wdata == T_s;  // T
  wire c_pc = i_addr == (hold ? pc_s : pc_n);  // next PC
  wire c_swe = s_we == (!hold && (push || repl));
  wire c_sa = hold ? s_addr == DS : push ? s_addr == DS1 : pop ? s_addr == DSm1 : s_addr == DS;
  wire c_mwe = m_we == (!hold && ((is_st && !T_s[15]) || call || rpush));
  wire c_st = !is_st || (m_addr == T_s[AW-1:0] && (fresh || T_s[15] || m_wdata == N));
  wire c_io = io_we == io_st && io_re == (prev == 2'd3) &&
      (!io_st || (io_addr == T_s[14:0] && (fresh || io_wdata == N))) && (prev != 2'd3 || io_addr == T_s[14:0]);
  wire c_cl = hold || !call || (m_addr == RS1 && m_wdata[PW-1:0] == pc_s + 1'b1);
  wire c_rp = hold || !rpush || (m_addr == RS1 && (fresh || m_wdata == N));
  wire c_ld = !is_ld || m_addr == T_s[AW-1:0];
  wire c_lda = !is_lda || m_addr == A_s;
  wire c_ra = (is_st || is_ld || is_lda || call || rpush) ||
      m_addr == ((!hold && alu && (r || (P && !(S && L)))) ? RSm1 : RS);  // port 2 tracks R otherwise
  wire c_all = c_N && c_R && c_L && c_T && c_pc && c_swe && c_sa && c_mwe && c_st && c_cl && c_rp && c_ld &&
      c_lda && c_ra && c_io;
  always @* begin
    if (rst) assert (!s_we && !m_we && !io_we && !io_re && i_addr == 0);
    if (chk) assert (c_all);
  end

  always @(posedge clk) begin
    if (rst) begin
      pc_s  <= 0;
      sp_s  <= 0;
      rsp_s <= 0;
      tv    <= 0;
      cv    <= 0;
      av    <= 0;
      fresh <= 1'b1;
      prev  <= 0;
      stale <= 0;
    end else if (hold) begin
      stale <= is_st;
    end else begin
      stale <= 1'b0;
      pc_s  <= pc_n;
      sp_s  <= push ? sp_s + 1'b1 : pop ? sp_s - 1'b1 : sp_s;
      rsp_s <= (call || rpush) ? rsp_s + 1'b1 : rpop ? rsp_s - 1'b1 : rsp_s;
      T_s   <= T_n;
      C_s   <= C_n;
      tv    <= tv_n;
      cv    <= cv_n;
      if (is_aset) begin
        A_s <= T_s[AW-1:0];
        av  <= tv;
      end else if (is_lda) A_s <= A_s + 1'b1;
      fresh <= 1'b0;
      prev  <= is_st ? 2'd1 : (WITH_IO && is_ld && T_s[15]) ? 2'd3 : (is_ld || is_lda) ? 2'd2 : 2'd0;
      ldval <= mem[is_lda?A_s : T_s[AW-1:0]];
    end
  end
endmodule
`default_nettype wire
