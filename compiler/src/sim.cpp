// miser16cc: disassembler (miser16asm.py syntax) and an instruction-level model with the stacks in data memory, as in the RTL.
#include "link.hpp"

static string aluword(u16 e) {
  static const struct { const char *n; u16 e; } w[] = {
    {"nop", 0x4000}, {"dup", 0x4020}, {"over", 0x4120}, {"swap", 0x4140}, {"drop", 0x4160}, {"nip", 0x4060}, {"+", 0x4860}, {"-", 0x4960}, {"+c", 0x4A60}, {"-c", 0x4B60},
    {"and", 0x4360}, {"or", 0x4460}, {"xor", 0x4560}, {"invert", 0x4600}, {"u2/", 0x5000}, {"2/", 0x5100}, {"<", 0x5960}, {"u<", 0x5B60}, {"0=", 0x5D00}, {"0<>", 0x5F00},
    {"ld", 0x4008}, {"lda", 0x4009}, {"qr", 0x4200}, {"q", 0x4220}, {"!", 0x4170}, {"!a", 0x4070}, {"a!", 0x4178}, {"mul", 0x4019}, {"mulh", 0x401D}, {"r>", 0x4224}, {"n>r", 0x4062}, {"rdrop", 0x4004}, {"exit", 0x4080}};
  for (auto &x : w) if (x.e == e) return x.n;
  for (auto &x : w) if ((x.e | 0x80) == e && !(x.e & 0x1f)) return string(x.n) + ".ret";
  static const char *fn[4][8] = {{"T", "N", "Q", "N&T", "N|T", "N^T", "~T", "0"}, {"N+T", "N-T", "N+T+C", "N-T-!C", "?", "?", "?", "?"}, {"T>>1", "T>>>1", "?", "?", "?", "?", "?", "?"}, {"?", "N<T", "?", "Nu<T", "?", "T==0", "?", "T!=0"}};
  static const char *dd[4] = {"", ",push", ",N:=T", ",pop"};
  string s = string("[T:=") + fn[e >> 11 & 3][e >> 8 & 7] + dd[e >> 5 & 3];
  int m = e >> 3 & 3; bool a = e & 1;
  if (m == 2) s += ",store"; if (m == 1) s += a ? ",lda" : ",ld"; if (m == 3) s += a ? (e & 4 ? ",mulh" : ",mul") : ",a!";
  if ((e & 4) && !(m == 3 && a)) s += ",r-"; if (e & 2) s += ",r+N"; if (e & 0x80) s += ",ret";
  return s + "]";
}
string disasm(const Output &o) {
  string s; size_t l = 0; char b[200];
  map<int, string> names; for (auto &x : o.labels) { string &n = names[x.first]; if (n.empty() || n[0] == 'L') n = x.second; }
  for (size_t pc = 0; pc < o.code.size(); pc++) {
    for (; l < o.labels.size() && o.labels[l].first <= (int)pc; l++) s += o.labels[l].second + ":\n";
    u16 c = o.code[pc]; string t;
    if (c >> 15) { int v = c & 0x7fff; if (v & 0x4000) v -= 0x8000; t = "lit " + std::to_string(v); for (auto &x : o.vars) if (v >= std::get<0>(x) && v < std::get<0>(x) + std::get<1>(x) && v > 0) t += "      # maybe " + std::get<2>(x) + (v > std::get<0>(x) ? "+" + std::to_string(v - std::get<0>(x)) : ""); }
    else if (c >> 14 == 0) { static const char *k[] = {"jmp", "jz", "call", "jna"}; int a = c & 0xfff; t = string(k[c >> 12 & 3]) + " " + (names.count(a) ? names[a] : std::to_string(a)); }
    else t = aluword(c);
    snprintf(b, sizeof b, "  %4zu  %04x  %s\n", pc, c, t.c_str()); s += b;
  }
  return s;
}

SimResult simulate(const Output &o, long maxcyc, bool echo) {
  SimResult r; vector<u16> mem = o.data; int AM = (1 << O.aw) - 1, SM = (1 << O.spw) - 1, RM = (1 << O.rpw) - 1, PM = (1 << O.pw) - 1, SB = (1 << O.aw) - (1 << O.spw);
  vector<u16> code = o.code; code.resize(1 << O.pw, 0);
  u16 T = 0; int pc = 0, sp = 0, rsp = 0, A = 0, C = 0; long d = 0, rr = 0; int pend = 0; u16 q = 0, latch = 0;   // pend: 0 R, 1 word, 2 undefined
  char buf[160]; auto bad = [&](const char *m) { snprintf(buf, sizeof buf, "cycle %ld, pc %d: %s", r.cycles, pc, m); r.error = buf; };
  r.prof.assign(1 << O.pw, 0);
  while (r.cycles < maxcyc) {
    u16 i = code[pc]; r.cycles++; r.prof[pc]++; int npc = (pc + 1) & PM; int pd = pend; pend = 0; u16 N = mem[SB + sp], Q = pd == 1 ? q : mem[rsp];
    auto push = [&](u16 v) { sp = (sp + 1) & SM; mem[SB + sp] = v; if (++d > (1 << O.spw)) bad("data stack overflow"); };
    auto pop = [&]() { sp = (sp - 1) & SM; if (--d < 0) bad("data stack underflow"); };
    auto rpush = [&](u16 v) { rsp = (rsp + 1) & RM; mem[rsp] = v; if (++rr > (1 << O.rpw)) bad("return stack overflow"); };
    auto rpop = [&]() { rsp = (rsp - 1) & RM; if (--rr < 0) bad("return stack underflow"); };
    if (i >> 15) { push(T); T = (i & 0x4000) ? i : i & 0x7fff; if (i & 0x4000) T |= 0x8000; }
    else if (i >> 14 == 0) {
      int t = i & 0xfff & PM;
      switch (i >> 12 & 3) {
      case 0: if (t == pc) { r.halted = true; r.T = T; return r; } npc = t; break;
      case 1: { bool z = T == 0; T = N; pop(); if (z) npc = t; break; }
      case 2: rpush((u16)(npc | 0xA000)); npc = t; break;       // upper bits undefined
      case 3: if (pd) bad("jna right after a load, store or multiply"); if ((A & AM) != (Q & AM)) npc = t; break;
      }
    } else {
      int ss = i >> 11 & 3, f = i >> 8 & 7, dd = i >> 5 & 3; bool ret = i & 0x80, S = i & 16, L = i & 8, P = i & 4, NN = i & 2, a = i & 1; u16 Tn = 0;
      bool st = S && !L, ld = L && !S, mul = S && L && a, as = S && L && !a;
      if (i & 0x2000) bad("reserved instruction"); if (mul && !O.mul) bad("multiply without MUL");
      if (ss == 0 && f == 2 && pd == 2) bad("Q read right after a store");
      if (ret && pd) bad("return right after a load, store or multiply");
      switch (ss) {
      case 0: Tn = f == 0 ? T : f == 1 ? N : f == 2 ? Q : f == 3 ? N & T : f == 4 ? N | T : f == 5 ? N ^ T : f == 6 ? ~T : 0; break;
      case 1: { unsigned x = f & 1 ? (u16)~T : T, ci = f & 2 ? C : f & 1; unsigned s = N + x + ci; Tn = s; C = s >> 16; break; }
      case 2: Tn = T >> 1 | (f ? T & 0x8000 : 0); break;
      case 3: Tn = f == 1 ? (int16_t)N < (int16_t)T : f == 3 ? N < T : f == 5 ? T == 0 : T != 0; break;
      }
      if (st) { if (T & 0x8000) { r.io.push_back({T, N}); if (echo && T == 0xC001) { putchar(N & 255); fflush(stdout); } } else { int x = T & AM; if (x <= RM || x >= SB) bad("store into a hardware stack"); mem[x] = N; } pend = 2; }
      if (ld) { int x = a ? A : T; if (!a && (T & 0x8000)) { q = 0; if (T == 0xC010) { static_cast<void>(0); q = (u16)r.cycles; latch = (u16)(r.cycles >> 16); } else if (T == 0xC011) q = latch; } else { x &= AM; if (!a && (x <= RM || x >= SB)) bad("load from a hardware stack"); q = mem[x]; } pend = 1; if (a) A = (A + 1) & AM; }
      if (mul) { unsigned p = (unsigned)T * N; q = P ? p >> 16 : p; pend = 1; }
      if (as) A = T & AM;
      if (dd == 1) push(T); else if (dd == 2) mem[SB + sp] = T; else if (dd == 3) pop();
      if (ret) { npc = mem[rsp] & PM; rpop(); }
      if (P && !mul) rpop(); if (NN) rpush(N);
      T = Tn;
    }
    if (!r.error.empty()) return r;
    pc = npc;
  }
  r.T = T; r.error = "cycle limit reached"; return r;
}
