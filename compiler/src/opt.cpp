// miser16cc: machine-independent optimization on the SSA form, and lowering to what the core can do.
#include "ir.hpp"

const char *opname[] = {"nop", "const", "gaddr", "faddr", "param", "phi", "add", "sub", "addc", "subc", "and", "or", "xor", "not", "shr1", "sar1", "lts", "ltu", "eqz", "nez", "mullo", "mulhi", "mul", "shl", "shr", "sar", "load", "store", "call", "icall", "res", "assume"};

void dump(const Func &f, FILE *o) {
  fprintf(o, "function %s(%d) -> %d%s\n", f.name.c_str(), f.nparam, f.nret, f.recursive ? " recursive" : "");
  auto val = [&](int i) { const Ins &x = f.v[i]; if (x.op == O_CONST) return "#" + std::to_string(sx16(x.imm)); if (x.op == O_GADDR || x.op == O_FADDR) return "&" + x.sym->name + (x.imm ? "+" + std::to_string(x.imm) : ""); return "v" + std::to_string(i); };
  for (size_t b = 0; b < f.b.size(); b++) {
    if (f.b[b].dead) continue;
    fprintf(o, " b%zu (depth %d; preds", b, f.b[b].depth); for (int p : f.b[b].preds) fprintf(o, " b%d", p); fprintf(o, ")\n");
    for (auto *l : {&f.b[b].phis, &f.b[b].ins}) for (int i : *l) {
      const Ins &x = f.v[i]; if (x.op == O_NOP) continue;
      fprintf(o, "   v%d = %s%s%s", i, opname[x.op], x.vol ? ".vol" : "", x.pure ? ".pure" : ""); if (x.sym) fprintf(o, " %s", x.sym->name.c_str());
      for (int a : x.a) fprintf(o, " %s", val(a).c_str());
      if (x.op == O_PARAM || x.op == O_CALL || x.op == O_RES || x.op == O_CONST) fprintf(o, " [%d]", x.imm);
      fprintf(o, "\n");
    }
    const Term &t = f.b[b].term;
    if (t.k == T_JMP) fprintf(o, "   jmp b%d\n", t.t);
    if (t.k == T_BR) fprintf(o, "   br %s ? b%d : b%d\n", val(t.c).c_str(), t.t, t.f);
    if (t.k == T_RET) { fprintf(o, "   ret"); for (int v : t.vals) fprintf(o, " %s", val(v).c_str()); fprintf(o, "\n"); }
    if (t.k == T_TABLE) { fprintf(o, "   table %s:", val(t.c).c_str()); for (int v : t.tbl) fprintf(o, " b%d", v); fprintf(o, "\n"); }
  }
}

bool is_pure(const Ins &i) {
  switch (i.op) {
  case O_LOAD: return !i.vol;           // may be dropped when unused
  case O_STORE: case O_ICALL: case O_ASSUME: return false;
  case O_CALL: return i.pure;
  default: return true;
  }
}
static bool leaf(const Ins &i) { return i.op == O_CONST || i.op == O_GADDR || i.op == O_FADDR; }

template <class Fn> static void succs(const Term &t, Fn fn) {
  if (t.k == T_JMP) fn(t.t);
  else if (t.k == T_BR) { fn(t.t); fn(t.f); }
  else if (t.k == T_TABLE) { set<int> s(t.tbl.begin(), t.tbl.end()); for (int x : s) fn(x); }
}

namespace {
struct Opt {
  Func &f;
  vector<int> rep;
  map<std::tuple<int, int, Sym *>, int> leaves;
  bool changed = false;
  Opt(Func &f) : f(f) {}

  int find(int v) { while ((int)rep.size() <= v) rep.push_back((int)rep.size()); while (rep[v] != v) { while ((int)rep.size() <= rep[v]) rep.push_back((int)rep.size()); v = rep[v]; } return v; }
  int K(int c) { return mkleaf(O_CONST, c & 0xffff, nullptr); }
  int mkleaf(Op o, int imm, Sym *s) {
    auto k = std::make_tuple((int)o, imm, s); auto it = leaves.find(k);
    if (it != leaves.end()) return it->second;
    int v = f.add(-1, o, {}, imm, s); leaves[k] = v; return v;
  }
  void replace(int v, int w) { w = find(w); if (find(v) != w) { rep[find(v)] = w; changed = true; } }
  void rewrite() {
    for (auto &i : f.v) for (int &a : i.a) a = find(a);
    for (auto &b : f.b) { if (b.term.c >= 0) b.term.c = find(b.term.c); for (int &x : b.term.vals) x = find(x); }
  }

  // constants float: they belong to no block
  void floatleaves() {
    for (size_t v = 0; v < f.v.size(); v++) if (leaf(f.v[v]) && f.v[v].blk < 0) leaves[{(int)f.v[v].op, f.v[v].imm, f.v[v].sym}] = (int)v;
    for (auto &b : f.b) {
      vector<int> n;
      for (int v : b.ins) if (leaf(f.v[v])) replace(v, mkleaf(f.v[v].op, f.v[v].imm & 0xffff, f.v[v].sym)); else n.push_back(v);
      b.ins = n;
    }
    rewrite();
  }

  bool isk(int v) { return f.v[v].op == O_CONST; }
  int kv(int v) { return f.v[v].imm & 0xffff; }
  bool isbool(int v) { Op o = f.v[v].op; if (o == O_LTS || o == O_LTU || o == O_EQZ || o == O_NEZ) return true; if (o == O_CONST) return kv(v) < 2; if (o == O_AND) return isbool(f.v[v].a[0]) || isbool(f.v[v].a[1]); if (o == O_OR || o == O_XOR) return isbool(f.v[v].a[0]) && isbool(f.v[v].a[1]);
    if (o == O_CALL && f.v[v].pure && (f.v[v].sym->name == "__lts32" || f.v[v].sym->name == "__ltu32")) return true; return false; }
  // bits that can be set in v
  int bits(int v, int d = 4) {
    const Ins &i = f.v[v]; if (isbool(v)) return 1; if (!d) return 0xffff;
    switch (i.op) {
    case O_CONST: return kv(v);
    case O_LOAD: return i.imm ? i.imm : 0xffff;
    case O_AND: return bits(i.a[0], d - 1) & bits(i.a[1], d - 1);
    case O_OR: case O_XOR: return bits(i.a[0], d - 1) | bits(i.a[1], d - 1);
    case O_MUL: { long m = (long)bits(i.a[0], d - 1) * bits(i.a[1], d - 1); if (m < 0x10000) { int r = 1; while (r < m) r = r * 2 + 1; return r; } break; }
    case O_SHR1: return bits(i.a[0], d - 1) >> 1;
    case O_SHR: if (isk(i.a[1])) return bits(i.a[0], d - 1) >> (kv(i.a[1]) & 15); break;
    case O_SHL: if (isk(i.a[1])) return bits(i.a[0], d - 1) << (kv(i.a[1]) & 15) & 0xffff; break;
    default: break;
    }
    return 0xffff;
  }
  int blk_of(int v) { return f.v[v].blk; }
  int pos = 0; vector<int> *curins = nullptr; int curb = -1;
  int mk(Op o, vector<int> a, int imm = 0, Sym *s = nullptr) {     // new instruction before the current one
    int v = f.add(-1, o, std::move(a), imm, s); f.v[v].blk = curb;
    curins->insert(curins->begin() + pos, v); pos++;
    return v;
  }

  bool fold32(const Ins &c, uint32_t &r) {
    for (int q : c.a) if (!isk(q)) return false; const string &n = c.sym->name; if (!c.sym->lib) return false;
    auto P = [&](int k) { return (uint32_t)kv(c.a[k]); }; auto W = [&](int k) { return P(k) | P(k + 1) << 16; };
    if (n == "__shl32") { int s = P(2); r = s > 31 ? 0 : W(0) << s; return true; }
    if (n == "__shr32") { int s = P(2); r = s > 31 ? 0 : W(0) >> s; return true; }
    if (n == "__sar32") { int s = P(2); r = (int32_t)W(0) >> (s > 31 ? 31 : s); return true; }
    if (n == "__mul32") { r = W(0) * W(2); return true; }
    if (n == "__umul32") { r = P(0) * P(1); return true; }
    if (n == "__smul32") { r = sx16(P(0)) * sx16(P(1)); return true; }
    if ((n == "__udiv32" || n == "__umod32") && W(2)) { r = n == "__udiv32" ? W(0) / W(2) : W(0) % W(2); return true; }
    return false;
  }

  // returns a replacement value, or -1; may change the instruction in place
  int simplify(int v) {
    Ins &i = f.v[v];
    auto A = [&](int k) { return i.a[k]; };
    bool k1 = i.a.size() > 1 && isk(i.a[1]), k0 = i.a.size() > 0 && isk(i.a[0]);
    switch (i.op) {
    case O_ADD: case O_AND: case O_OR: case O_XOR: case O_MUL: case O_MULLO: case O_MULHI:
      if (carryused[v]) { if (k0 && !k1) { std::swap(i.a[0], i.a[1]); } return -1; }
      if ((k0 && !k1) || (!k0 && !k1 && leaf(f.v[A(0)]) && !leaf(f.v[A(1)]))) { std::swap(i.a[0], i.a[1]); std::swap(k0, k1); changed = true; }
      break;
    default: break;
    }
    if (v < (int)carryused.size() && carryused[v]) return -1;
    int a = i.a.size() > 0 ? A(0) : -1, b = i.a.size() > 1 ? A(1) : -1;
    int x = k0 ? kv(a) : 0, y = k1 ? kv(b) : 0;
    auto two = [&](Op o, int p, int q) { i.op = o; i.a = {p, q}; changed = true; return -1; };
    auto one = [&](Op o, int p) { i.op = o; i.a = {p}; changed = true; return -1; };
    switch (i.op) {
    case O_ADD:
      if (k0 && k1) return K(x + y);
      if (k1 && y == 0) return a;
      if (k1 && f.v[a].op == O_GADDR) return mkleaf(O_GADDR, (f.v[a].imm + y) & 0xffff, f.v[a].sym);
      if (k1 && f.v[a].op == O_ADD && isk(f.v[a].a[1]) && !carryused[a]) return two(O_ADD, f.v[a].a[0], K(kv(f.v[a].a[1]) + y));
      if (k1 && f.v[a].op == O_SUB && isk(f.v[a].a[0]) && !carryused[a]) return two(O_SUB, K(kv(f.v[a].a[0]) + y), f.v[a].a[1]);
      // (x + c) + z -> (x + z) + c, so that offsets gather at the outside
      if (!k1 && f.v[a].op == O_ADD && isk(f.v[a].a[1]) && !carryused[a]) { int t = mk(O_ADD, {f.v[a].a[0], b}); return two2(v, O_ADD, t, f.v[a].a[1]); }
      if (!k1 && f.v[b].op == O_ADD && isk(f.v[b].a[1]) && !carryused[b]) { int t = mk(O_ADD, {a, f.v[b].a[0]}); return two2(v, O_ADD, t, f.v[b].a[1]); }
      if (!k1 && f.v[b].op == O_GADDR && f.v[b].imm) { Sym *s = f.v[b].sym; int o = f.v[b].imm; int t = mk(O_ADD, {a, mkleaf(O_GADDR, 0, s)}); return two2(v, O_ADD, t, K(o)); }
      if (!k1 && f.v[b].op == O_SUB && isk(f.v[b].a[0]) && kv(f.v[b].a[0]) == 0 && !carryused[b]) return two(O_SUB, a, f.v[b].a[1]);
      if (!k1 && f.v[a].op == O_SUB && isk(f.v[a].a[0]) && kv(f.v[a].a[0]) == 0 && !carryused[a]) return two(O_SUB, b, f.v[a].a[1]);
      break;
    case O_SUB:
      if (k0 && k1) return K(x - y);
      if (a == b) return K(0);
      if (k1) return two(O_ADD, a, K(-y));
      if (f.v[a].op == O_GADDR && f.v[b].op == O_GADDR && f.v[a].sym == f.v[b].sym) return K(f.v[a].imm - f.v[b].imm);
      if (f.v[a].op == O_ADD && !carryused[a]) { if (f.v[a].a[0] == b) return f.v[a].a[1]; if (f.v[a].a[1] == b) return f.v[a].a[0]; }
      if (f.v[a].op == O_ADD && isk(f.v[a].a[1]) && !carryused[a]) { int t = mk(O_SUB, {f.v[a].a[0], b}); return two2(v, O_ADD, t, f.v[a].a[1]); }
      if (f.v[b].op == O_ADD && isk(f.v[b].a[1]) && !carryused[b]) { int c = kv(f.v[b].a[1]); int t = mk(O_SUB, {a, f.v[b].a[0]}); return two2(v, O_ADD, t, K(-c)); }
      break;
    case O_AND:
      if (k0 && k1) return K(x & y);
      // Two inclusive signed bounds become one unsigned comparison. The
      // subtraction wraps in one word, including intervals crossing zero.
      if (f.v[a].op == O_EQZ && f.v[b].op == O_EQZ) {
        for (int side : {a, b}) {
          const Ins &lower = f.v[f.v[side].a[0]];
          const Ins &upper = f.v[f.v[side == a ? b : a].a[0]];
          if (lower.op != O_LTS || upper.op != O_LTS || lower.a[0] != upper.a[1] ||
              !isk(lower.a[1]) || !isk(upper.a[0])) continue;
          int low = sx16(kv(lower.a[1])), high = sx16(kv(upper.a[0]));
          if (high < low) return K(0);
          if (high - low == 65535) return K(1);
          int offset = mk(O_ADD, {lower.a[0], K(-low)});
          return two2(v, O_LTU, offset, K(high - low + 1));
        }
      }
      if (k1 && y == 0) return b;
      if (k1 && (bits(a) & ~y) == 0) return a;
      if (a == b) return a;
      if (k1 && f.v[a].op == O_AND && isk(f.v[a].a[1])) return two(O_AND, f.v[a].a[0], K(kv(f.v[a].a[1]) & y));
      if (k1 && f.v[a].op == O_CALL && f.v[a].pure && f.v[a].a.size() == 3 && isk(f.v[a].a[2]) && (f.v[a].sym->name == "__shr32" || f.v[a].sym->name == "__sar32")) {
        int s = kv(f.v[a].a[2]);              // bits of the low word that come from the low word
        if (s < 16 && y < (0x10000 >> s)) { int t = mk(O_SHR, {f.v[a].a[0], K(s)}); return two2(v, O_AND, t, b); }
      }
      if (k1 && y == 1 && f.v[a].op == O_NOT) { int t = mk(O_AND, {f.v[a].a[0], b}); return one2(v, O_EQZ, t); }
      break;
    case O_OR:
      if (k0 && k1) return K(x | y);
      if (k1 && y == 0) return a;
      if (k1 && y == 0xffff) return b;
      if (a == b) return a;
      if (k1 && !(bits(a) & y)) return two(O_XOR, a, b);
      break;
    case O_XOR:
      if (k0 && k1) return K(x ^ y);
      if (k1 && y == 0) return a;
      if (k1 && y == 0xffff) return one(O_NOT, a);
      if (k1 && y == 1 && isbool(a)) return one(O_EQZ, a);
      if (a == b) return K(0);
      if (k1 && f.v[a].op == O_XOR && isk(f.v[a].a[1])) return two(O_XOR, f.v[a].a[0], K(kv(f.v[a].a[1]) ^ y));
      break;
    case O_NOT:
      if (k0) return K(~x);
      if (f.v[a].op == O_NOT) return f.v[a].a[0];
      break;
    case O_SHR1: if (k0) return K(x >> 1);
      if ((f.v[a].op == O_XOR || f.v[a].op == O_AND || f.v[a].op == O_OR) && isk(f.v[a].a[1]) && (nuse.size() <= (size_t)a || nuse[a] == 1)) { Op o = f.v[a].op; int c = kv(f.v[a].a[1]); int t = mk(O_SHR1, {f.v[a].a[0]}); return two2(v, o, t, K(c >> 1)); }
      break;
    case O_SAR1: if (k0) return K(sx16(x) >> 1); if (!(bits(a) & 0x8000)) return one(O_SHR1, a); break;
    case O_SHL: case O_SHR: case O_SAR: {
      if (k1 && (y & 15) == 0 && y < 16) return a;
      if (k1) y &= 15;
      if (k0 && k1) return K(i.op == O_SHL ? x << y : i.op == O_SHR ? x >> y : sx16(x) >> y);
      if (k0 && x == 0) return a;
      if (i.op == O_SAR && !(bits(a) & 0x8000)) { i.op = O_SHR; changed = true; }
      if (k1 && f.v[a].op == i.op && isk(f.v[a].a[1])) { int s = kv(f.v[a].a[1]) + y; if (s > 15) { if (i.op != O_SAR) return K(0); s = 15; } return two(i.op, f.v[a].a[0], K(s)); }
      if (k1 && i.op == O_SHR && f.v[a].op == O_SHL && kv(f.v[a].a[1]) == y && isk(f.v[a].a[1]) && y >= 1) { return two(O_AND, f.v[a].a[0], K(0xffff >> y)); }
      if (k1 && i.op == O_SHR && f.v[a].op == O_AND && isk(f.v[a].a[1]) && onlyuse(a)) { int m = kv(f.v[a].a[1]); int t = mk(O_SHR, {f.v[a].a[0], b}); return two2(v, O_AND, t, K(m >> y)); }
      break;
    }
    case O_MUL: case O_MULLO:
      if (k0 && k1) return K(x * y);
      if (k1 && y == 0) return b;
      if (k1 && y == 1) return a;
      if (k1 && !(y & (y - 1))) { int s = 0; while ((1 << s) < y) s++; return two(O_SHL, a, K(s)); }
      if (k1 && y == 0xffff) return two(O_SUB, K(0), a);
      if (k1 && f.v[a].op == O_MUL && isk(f.v[a].a[1])) return two(O_MUL, f.v[a].a[0], K(kv(f.v[a].a[1]) * y));
      if (k1 && f.v[a].op == O_ADD && isk(f.v[a].a[1]) && !carryused[a]) { int c = kv(f.v[a].a[1]); int t = mk(O_MUL, {f.v[a].a[0], b}); return two2(v, O_ADD, t, K(c * y)); }
      break;
    case O_MULHI: if (k0 && k1) return K(x * (unsigned)y >> 16); if (k1 && y < 2) return K(0); break;
    case O_LTS:
      if (k0 && k1) return K(sx16(x) < sx16(y));
      if (a == b) return K(0);
      if (k1 && y == 0x8000) return K(0);
      if (k0 && x == 0x7fff) return K(0);
      if ((k1 || k0) && !(bits(a) & 0x8000) && !(bits(b) & 0x8000)) return two(O_LTU, a, b);
      if (k1 && sx16(y) <= 0 && !(bits(a) & 0x8000)) return K(0);
      break;
    case O_LTU:
      if (k0 && k1) return K(x < y);
      if (a == b) return K(0);
      if (k1 && y == 0) return K(0);
      if (k0 && x == 0xffff) return K(0);
      if (k1 && y == 1) return one(O_EQZ, a);
      if (k0 && x == 0) return one(O_NEZ, b);
      if (k1 && bits(a) < y) return K(1);
      break;
    case O_EQZ:
      if (k0) return K(x == 0);
      if (f.v[a].op == O_NEZ) return one(O_EQZ, f.v[a].a[0]);
      if (f.v[a].op == O_EQZ) { int u = f.v[a].a[0]; if (isbool(u)) return u; return one(O_NEZ, u); }
      if (f.v[a].op == O_GADDR || f.v[a].op == O_FADDR) return K(0);
      if (f.v[a].op == O_SUB && !carryused[a]) { int t = mk(O_XOR, {f.v[a].a[0], f.v[a].a[1]}); return one2(v, O_EQZ, t); }
      break;
    case O_NEZ:
      if (k0) return K(x != 0);
      if (isbool(a)) return a;
      if (f.v[a].op == O_GADDR || f.v[a].op == O_FADDR) return K(1);
      break;
    case O_ADDC: case O_SUBC: {
      const Ins &l = f.v[i.a[2]];
      if (k0 && k1 && l.a.size() == 2 && isk(l.a[0]) && isk(l.a[1])) {
        int p = kv(l.a[0]), q = kv(l.a[1]);
        return i.op == O_ADDC ? K(x + y + (p + q > 0xffff)) : K(x - y - (p < q));
      }
      if (l.a.size() == 2 && isk(l.a[1]) && kv(l.a[1]) == 0) { if (i.op == O_ADDC) return two(O_ADD, a, b); return two(O_SUB, a, b); }
      if (i.op == O_ADDC && k0 && !k1) { std::swap(i.a[0], i.a[1]); changed = true; }
      break;
    }
    case O_RES: {
      const Ins &c = f.v[a]; if (c.op != O_CALL || !c.pure) break; uint32_t r;
      // Multiplication by zero or one. After the high result is
      // replaced, the low half simplifies as an ordinary word product.
      if (c.sym->name == "__mul32") for (int side : {0, 2}) {
        int lo = c.a[side], hi = c.a[side + 1];
        if (!isk(lo) || !isk(hi) || kv(hi)) continue;
        if (kv(lo) == 0) return K(0);
        if (kv(lo) == 1) return c.a[3 - side];
      }
      if (c.sym->name == "__umul32" && (long)bits(c.a[0]) * bits(c.a[1]) < 0x10000) return K(0);
      if (fold32(c, r)) return K(r >> 16);
      break;
    }
    case O_CALL: {
      if (!i.pure) break;
      { uint32_t r; if (i.imm == 2 && !hiused(v) && fold32(i, r)) return K(r & 0xffff); }
      const string &n = i.sym->name; bool all = true; for (int q : i.a) all &= isk(q);
      if (all) { if (n == "__sext") return K(x & 0x8000 ? 0xffff : 0);
        if (i.a.size() == 2 && y) { if (n == "__udiv") return K(x / y); if (n == "__umod") return K(x % y); if (n == "__sdiv") return K(sx16(x) / sx16(y)); if (n == "__smod") return K(sx16(x) % sx16(y)); }
      }
      if (n == "__sext" && !(bits(a) & 0x8000)) return K(0);
      // A left shift never transfers bits from high to low. When the
      // high result is dead, one word suffices for a fixed shift.
      if (n == "__shl32" && !hiused(v) && isk(i.a[2])) {
        int shift = i.a[2];
        if (kv(shift) >= 16) return K(0);
        i.imm = 0; i.sym = nullptr; i.pure = false;
        return two(O_SHL, a, shift);
      }
      if (n == "__mul32") {
        auto sg = [&](int lo, int hi) { if (isk(lo) && isk(hi)) return kv(hi) == (kv(lo) & 0x8000 ? 0xffff : 0); const Ins &h = f.v[hi]; return h.op == O_CALL && h.pure && h.sym->name == "__sext" && h.a[0] == lo; };
        auto z = [&](int hi) { return isk(hi) && kv(hi) == 0; };
        vector<int> q = i.a;
        if (!hiused(v)) { i.op = O_MUL; i.a = {q[0], q[2]}; i.imm = 0; i.sym = nullptr; changed = true; return -1; }
        if (z(q[1]) && z(q[3])) { i.sym = libsym("__umul32"); i.a = {q[0], q[2]}; changed = true; return -1; }
        if (sg(q[0], q[1]) && sg(q[2], q[3])) { i.sym = libsym("__smul32"); i.a = {q[0], q[2]}; changed = true; return -1; }
      } else if (n == "__umul32" || n == "__smul32") {
        if (!hiused(v)) { i.op = O_MUL; i.imm = 0; i.sym = nullptr; changed = true; return -1; }
      } else if (n == "__ltu32") {
        auto z = [&](int hi) { return isk(hi) && kv(hi) == 0; }; vector<int> q = i.a;
        if (z(q[1]) && z(q[3])) { i.op = O_LTU; i.a = {q[0], q[2]}; i.imm = 0; i.sym = nullptr; i.pure = false; changed = true; return -1; }
        if (z(q[0]) && z(q[1])) { int t = mk(O_OR, {q[2], q[3]}); f.v[v].imm = 0; f.v[v].sym = nullptr; f.v[v].pure = false; return one2(v, O_NEZ, t); }
        if (isk(q[2]) && kv(q[2]) == 0) { f.v[v].imm = 0; f.v[v].sym = nullptr; f.v[v].pure = false; return two2(v, O_LTU, q[1], q[3]); }
        if (isk(q[0]) && kv(q[0]) == 0xffff) { f.v[v].imm = 0; f.v[v].sym = nullptr; f.v[v].pure = false; return two2(v, O_LTU, q[1], q[3]); }
      } else if (n == "__lts32") {
        auto z = [&](int hi) { return isk(hi) && kv(hi) == 0; }; vector<int> q = i.a;
        auto plain = [&] { f.v[v].imm = 0; f.v[v].sym = nullptr; f.v[v].pure = false; };
        if (z(q[1]) && z(q[3])) { plain(); return two2(v, O_LTU, q[0], q[2]); }
        if (z(q[0]) && z(q[1])) {              // 0 < x: x is not negative and not zero
          int s = mk(O_LTS, {q[3], K(0)}), m = mk(O_ADD, {s, K(-1)}), o = mk(O_OR, {q[2], q[3]}), t = mk(O_AND, {o, m}); plain(); return one2(v, O_NEZ, t); }
        if (isk(q[2]) && kv(q[2]) == 0) { plain(); return two2(v, O_LTS, q[1], q[3]); }
      }
      break;
    }
    default: break;
    }
    return -1;
  }
  int two2(int v, Op o, int p, int q) { f.v[v].op = o; f.v[v].a = {p, q}; changed = true; return -1; }
  int one2(int v, Op o, int p) { f.v[v].op = o; f.v[v].a = {p}; changed = true; return -1; }
  vector<char> carryused, resused; vector<int> nuse;
  bool hiused(int v) { return v >= (int)resused.size() || resused[v]; }
  bool onlyuse(int v) { return v < (int)nuse.size() && nuse[v] == 1; }
  void count() {
    carryused.assign(f.v.size() + 4096, 0); nuse.assign(f.v.size(), 0); resused.assign(f.v.size(), 0);
    for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead) {
      for (auto *l : {&f.b[b].phis, &f.b[b].ins}) for (int v : *l) { const Ins &i = f.v[v]; if (i.op == O_ADDC || i.op == O_SUBC) carryused[i.a[2]] = 1; if (i.op == O_RES) resused[i.a[0]] = 1; for (int a : i.a) nuse[a]++; }
      if (f.b[b].term.c >= 0) nuse[f.b[b].term.c]++;
      for (int x : f.b[b].term.vals) nuse[x]++;
    }
  }

  void peep() {
    count();
    for (size_t b = 0; b < f.b.size(); b++) {
      if (f.b[b].dead) continue;
      // trivial phis
      for (int v : f.b[b].phis) {
        if (f.v[v].op != O_PHI) continue;
        int same = -1; bool ok = true;
        for (int a : f.v[v].a) { a = find(a); if (a == v || a == same) continue; if (same >= 0) { ok = false; break; } same = a; }
        if (ok) { replace(v, same < 0 ? K(0) : same); f.v[v].op = O_NOP; f.v[v].a.clear(); }
      }
      vector<int> ins; ins.swap(f.b[b].ins); curins = &f.b[b].ins; curb = (int)b;
      for (int v : ins) {
        for (int &a : f.v[v].a) a = find(a);
        pos = (int)curins->size();
        int r = f.v[v].op == O_NOP ? -1 : simplify(v);
        if (carryused.size() < f.v.size() + 64) carryused.resize(f.v.size() + 4096, 0);
        if (f.v[v].op == O_NOP) continue;
        if (r >= 0 && r != v) { replace(v, r); f.v[v].op = O_NOP; f.v[v].a.clear(); continue; }
        curins->push_back(v);
      }
      Term &t = f.b[b].term;
      if (t.c >= 0) t.c = find(t.c);
      if (t.k == T_BR) {
        const Ins c = f.v[t.c];
        if (c.op == O_NEZ) { t.c = c.a[0]; changed = true; }
        else if (c.op == O_EQZ) { t.c = c.a[0]; std::swap(t.t, t.f); changed = true; }
        else if (c.op == O_SUB && !carryused[t.c] && nuse[t.c] == 1) { f.v[t.c].op = O_XOR; changed = true; }
        else if (c.op == O_ADD && !carryused[t.c] && nuse[t.c] == 1 && isk(c.a[1])) { f.v[t.c].op = O_XOR; f.v[t.c].a[1] = K(-kv(c.a[1])); changed = true; }
      }
    }
    rewrite();
  }

  // ---- control flow ----
  void removeEdge(int from, int to) {
    auto &p = f.b[to].preds;
    for (size_t k = 0; k < p.size(); k++) if (p[k] == from) {
      p.erase(p.begin() + k);
      for (int v : f.b[to].phis) if (f.v[v].op == O_PHI) f.v[v].a.erase(f.v[v].a.begin() + k);
      return;
    }
  }
  bool cfg() {
    bool any = false;
    for (size_t b = 0; b < f.b.size(); b++) {
      Term &t = f.b[b].term;
      if (f.b[b].dead) continue;
      if (t.k == T_BR && (isk(t.c) || t.t == t.f)) {
        int keep = t.t == t.f ? t.t : kv(t.c) ? t.t : t.f, drop = keep == t.t ? t.f : t.t;
        if (t.t != t.f) removeEdge((int)b, drop); else removeEdge((int)b, keep);
        t.k = T_JMP; t.t = keep; t.c = -1; t.f = -1; any = true;
      }
      if (t.k == T_TABLE && isk(t.c)) {
        int k = kv(t.c); int keep = k < (int)t.tbl.size() ? t.tbl[k] : t.tbl[0];
        set<int> s(t.tbl.begin(), t.tbl.end()); for (int x : s) if (x != keep) removeEdge((int)b, x);
        t.k = T_JMP; t.t = keep; t.c = -1; t.tbl.clear(); any = true;
      }
    }
    // unreachable blocks
    vector<char> seen(f.b.size(), 0); vector<int> st{0}; seen[0] = 1;
    while (!st.empty()) { int b = st.back(); st.pop_back(); succs(f.b[b].term, [&](int s) { if (!seen[s]) { seen[s] = 1; st.push_back(s); } }); }
    for (size_t b = 0; b < f.b.size(); b++) if (!seen[b] && !f.b[b].dead) {
      succs(f.b[b].term, [&](int s) { if (seen[s]) removeEdge((int)b, s); });
      f.b[b].dead = true; f.b[b].ins.clear(); f.b[b].phis.clear(); f.b[b].term = Term(); f.b[b].preds.clear(); any = true;
    }
    // skip blocks that only jump
    for (size_t b = 1; b < f.b.size(); b++) {
      Block &B = f.b[b];
      if (B.dead || !B.ins.empty() || B.term.k != T_JMP || B.term.t == (int)b) continue;
      bool phi = false; for (int v : B.phis) phi |= f.v[v].op == O_PHI;
      if (phi) continue;
      int s = B.term.t; bool sphi = false; for (int v : f.b[s].phis) sphi |= f.v[v].op == O_PHI;
      vector<int> pr = B.preds; bool ok = true;
      for (int p : pr) { if (p == (int)b) ok = false; if (std::count(f.b[s].preds.begin(), f.b[s].preds.end(), p) && (sphi || 1)) ok = false; }
      if (!ok || pr.empty()) continue;
      int k = (int)(std::find(f.b[s].preds.begin(), f.b[s].preds.end(), (int)b) - f.b[s].preds.begin());
      for (size_t q = 0; q < pr.size(); q++) {
        Term &t = f.b[pr[q]].term;
        if (t.t == (int)b) t.t = s;
        if (t.f == (int)b) t.f = s;
        for (int &x : t.tbl) if (x == (int)b) x = s;
        if (q == 0) f.b[s].preds[k] = pr[0];
        else { f.b[s].preds.push_back(pr[q]); for (int v : f.b[s].phis) if (f.v[v].op == O_PHI) f.v[v].a.push_back(f.v[v].a[k]); }
      }
      B.dead = true; B.preds.clear(); B.term = Term(); any = true;
    }
    // merge a block into its only predecessor
    for (size_t b = 0; b < f.b.size(); b++) {
      while (!f.b[b].dead && f.b[b].term.k == T_JMP) {
        int s = f.b[b].term.t;
        if (s == (int)b || s == 0 || f.b[s].preds.size() != 1) break;
        for (int v : f.b[s].phis) if (f.v[v].op == O_PHI) { replace(v, f.v[v].a[0]); f.v[v].op = O_NOP; }
        for (int v : f.b[s].ins) { f.v[v].blk = (int)b; f.b[b].ins.push_back(v); }
        f.b[b].term = f.b[s].term;
        succs(f.b[b].term, [&](int x) { for (int &p : f.b[x].preds) if (p == s) p = (int)b; });
        f.b[s].dead = true; f.b[s].ins.clear(); f.b[s].phis.clear(); f.b[s].preds.clear(); f.b[s].term = Term(); any = true;
      }
    }
    // c ? 1 : 0 -> flag
    for (size_t b = 0; b < f.b.size(); b++) {
      Term &t = f.b[b].term;
      if (f.b[b].dead || t.k != T_BR) continue;
      int T = t.t, F = t.f, J = -1;
      auto empty = [&](int x) { return f.b[x].ins.empty() && f.b[x].preds.size() == 1 && f.b[x].term.k == T_JMP && nophi(x); };
      int pt = -1, pf = -1;
      if (T == F) continue;
      if (empty(T) && empty(F) && f.b[T].term.t == f.b[F].term.t) { J = f.b[T].term.t; pt = T; pf = F; }
      else if (empty(T) && f.b[T].term.t == F) { J = F; pt = T; pf = (int)b; }
      else if (empty(F) && f.b[F].term.t == T) { J = T; pf = F; pt = (int)b; }
      if (J < 0 || J == (int)b) continue;
      auto &pr = f.b[J].preds;
      int kt = (int)(std::find(pr.begin(), pr.end(), pt) - pr.begin()), kf = (int)(std::find(pr.begin(), pr.end(), pf) - pr.begin());
      bool ok = true; int n = 0;
      for (int v : f.b[J].phis) if (f.v[v].op == O_PHI) {
        int x = find(f.v[v].a[kt]), y = find(f.v[v].a[kf]); n++;
        if (x == y) continue;
        if (!(isk(x) && isk(y) && ((kv(x) == 1 && kv(y) == 0) || (kv(x) == 0 && kv(y) == 1)))) ok = false;
      }
      if (!ok || !n) continue;
      curins = &f.b[b].ins; curb = (int)b; pos = (int)curins->size();
      vector<pair<int, int>> nv;
      for (int v : f.b[J].phis) if (f.v[v].op == O_PHI) {
        int x = find(f.v[v].a[kt]), y = find(f.v[v].a[kf]);
        nv.push_back({v, x == y ? x : mk(kv(x) ? O_NEZ : O_EQZ, {t.c})});
      }
      // b now goes straight to J
      if (pt != (int)b) { removeEdge((int)b, pt); }
      if (pf != (int)b) { removeEdge((int)b, pf); }
      for (int e : {pt, pf}) if (e != (int)b) { removeEdge(e, J); f.b[e].dead = true; f.b[e].term = Term(); } else removeEdge((int)b, J);
      f.b[J].preds.push_back((int)b); for (auto &q : nv) f.v[q.first].a.push_back(q.second);
      t.k = T_JMP; t.t = J; t.f = -1; t.c = -1; any = true;
    }
    if (any) { rewrite(); changed = true; }
    return any;
  }
  bool nophi(int b) { for (int v : f.b[b].phis) if (f.v[v].op == O_PHI) return false; return true; }

  // In a switch whose arms only select constants, replace each
  // selected word with a read from a small data table. Duplicate cases
  // may share a chain of empty blocks. Reject cycles or outside entries.
  bool constant_switch() {
    for (int b = 0; b < (int)f.b.size(); ++b) {
      Term &t = f.b[b].term;
      if (f.b[b].dead || t.k != T_TABLE || t.tbl.empty() || t.tbl.size() > 16) continue;
      set<int> arms;
      vector<int> p;
      int to = -1;
      bool ok = true;
      for (int x : t.tbl) {
        int from = b;
        int guard = 0;
        while (x != b && f.b[x].term.k == T_JMP && f.b[x].ins.empty() && nophi(x)) {
          if (++guard > (int)f.b.size()) return false;
          arms.insert(x);
          from = x;
          x = f.b[x].term.t;
        }
        if (to < 0) to = x;
        if (to != x || x == b) {
          ok = false;
          break;
        }
        auto &pr = f.b[to].preds;
        auto edge = std::find(pr.begin(), pr.end(), from);
        if (edge == pr.end()) {
          ok = false;
          break;
        }
        p.push_back(edge - pr.begin());
      }
      if (!ok || to <= 0 || nophi(to)) continue;
      arms.insert(to);
      for (int x : arms)
        for (int a : f.b[x].preds)
          if (a != b && (!arms.count(a) || a == to)) ok = false;
      if (!ok) continue;
      for (int v : f.b[to].phis)
        if (f.v[v].op == O_PHI)
          for (int a : f.v[v].a)
            if (!isk(a) && (f.v[a].op != O_GADDR || f.v[a].sym->owner)) ok = false;
      if (!ok || f.b[to].phis.size() > 2) continue;
      for (int v : f.b[to].phis)
        if (f.v[v].op == O_PHI) {
          Sym *data = M.fresh(".switch");
          data->defined = true;
          data->size = t.tbl.size();
          for (int index : p) {
            auto &item = f.v[f.v[v].a[index]];
            data->init.push_back(InitWord{(uint16_t)item.imm, item.sym});
          }
          int addr = f.add(b, O_ADD, {t.c, mkleaf(O_GADDR, 0, data)});
          int result = f.add(b, O_LOAD, {addr});
          replace(v, result);
          f.v[v].op = O_NOP;
          f.v[v].a.clear();
        }
      t.k = T_JMP;
      t.c = -1;
      t.t = to;
      t.tbl.clear();
      f.b[to].preds = {b};
      for (int arm : arms)
        if (arm != to) {
          f.b[arm].dead = true;
          f.b[arm].term = Term();
          f.b[arm].preds.clear();
        }
      changed = true;
      rewrite();
      return true;
    }
    return false;
  }

  // If each incoming block ends with the same operation, compute it
  // once at the join. Only the differing operands still need phis.
  // Keep carry pairs and multiword calls in their original blocks.
  bool sink_common_tail() {
    count();
    for (int b = 0; b < (int)f.b.size(); b++) {
      Block &join = f.b[b];
      const auto &pred = join.preds;
      if (join.dead || pred.size() < 3 || set<int>(pred.begin(), pred.end()).size() != pred.size()) continue;
      auto arm = [&](int q) { return q != b && f.b[q].term.k == T_JMP && !f.b[q].ins.empty(); };
      if (!std::all_of(pred.begin(), pred.end(), arm)) continue;
      for (int v : join.phis) {
        const Ins &phi = f.v[v];
        if (phi.op != O_PHI || phi.a.size() != pred.size()) continue;
        int first = phi.a[0];
        Ins common = f.v[first];
        if (common.op == O_PARAM || common.op == O_PHI || !is_pure(common) || common.vol || common.a.empty() ||
            common.op == O_RES || common.op == O_ADDC || common.op == O_SUBC ||
            (common.op == O_CALL && common.imm != 1))
          continue;
        bool ok = true;
        for (size_t j = 0; j < pred.size(); ++j) {
          int id = phi.a[j];
          auto &i = f.v[id];
          if (i.op != common.op || i.imm != common.imm || i.sym != common.sym || i.vol ||
              i.pure != common.pure || i.a.size() != common.a.size() || f.b[pred[j]].ins.back() != id ||
              nuse[id] != 1 || carryused[id]) {
            ok = false;
            break;
          }
          if (i.tc != common.tc) common.tc = 0;
        }
        if (!ok) continue;
        vector<int> args;
        for (size_t j = 0; j < common.a.size(); ++j) {
          vector<int> values;
          for (int id : phi.a) values.push_back(f.v[id].a[j]);
          if (std::all_of(values.begin(), values.end(), [&](int x) { return x == values[0]; }))
            args.push_back(values[0]);
          else
            args.push_back(f.add(b, O_PHI, values));
        }
        for (int q : pred) {
          auto &seq = f.b[q].ins;
          f.v[seq.back()] = Ins();
          seq.pop_back();
        }
        f.v[v] = common;
        f.v[v].blk = b;
        f.v[v].a = std::move(args);
        join.ins.insert(join.ins.begin(), v);
        join.phis.erase(std::find(join.phis.begin(), join.phis.end(), v));
        changed = true;
        return true;
      }
    }
    return false;
  }

  // Two loop counters can describe the same recurrence. Compare
  // their starting values and updates together, following a pair of
  // phis only once. Each pair must advance at the same loop header.
  bool same_value(int a, int b, set<pair<int, int>> &seen, int depth = 0) {
    if (a == b) return true;
    if (depth > 24 || seen.size() > 64) return false;
    const Ins &x = f.v[a], &y = f.v[b];
    if (x.op != y.op || x.a.size() != y.a.size() || x.imm != y.imm || x.sym != y.sym || x.a.empty())
      return false;
    if (x.op == O_PHI) {
      if (x.blk != y.blk) return false;
    } else if (!is_pure(x) || !is_pure(y) || x.op == O_LOAD || x.op == O_RES)
      return false;
    if (!seen.insert({a, b}).second) return true;
    for (size_t k = 0; k < x.a.size(); ++k)
      if (!same_value(x.a[k], y.a[k], seen, depth + 1)) return false;
    return true;
  }

  bool equivalent() {
    for (const Block &bl : f.b)
      if (!bl.dead)
        for (int v : bl.phis)
          if (f.v[v].op == O_PHI) {
            for (int w : bl.phis)
              if (w < v && f.v[w].op == O_PHI) {
                set<pair<int, int>> seen;
                if (same_value(v, w, seen)) {
                  replace(v, w);
                  f.v[v].op = O_NOP;
                  f.v[v].a.clear();
                  rewrite();
                  return true;
                }
              }
          }
    return false;
  }

  // Sparse chains of comparisons that select an argument and call
  // the same routine can use a short sequential lookup in compact code.
  bool sparse() {
    count();
    for (int start = 0; start < (int)f.b.size(); ++start) {
      if (f.b[start].depth || f.b[start].dead) continue;
      int b = start, key = -1, join = -1, previous = -1;
      Ins call;
      vector<int> matches, values, cases;
      while (matches.size() < 32) {
        const Block &B = f.b[b];
        const Term &t = B.term;
        if (t.k != T_BR || t.f == start || t.t == start || t.f == b || t.f == t.t || t.t == b) break;
        if (previous != -1 &&
            (B.ins.size() != 1 || B.ins.front() != t.c || !nophi(b) || B.preds != vector<int>{previous}))
          break;
        const Ins &x = f.v[t.c];
        if (x.op != O_XOR || !isk(x.a[1]) || nuse[t.c] != 1 || (key >= 0 && key != x.a[0])) break;
        const Block &arm = f.b[t.f];
        if (arm.preds != vector<int>{b} || !nophi(t.f) || arm.ins.size() != 1 || arm.term.k != T_JMP ||
            (join >= 0 && arm.term.t != join))
          break;
        const Ins &fn = f.v[arm.ins[0]];
        if (fn.op != O_CALL || fn.pure || fn.imm || fn.a.empty() || nuse[arm.ins[0]] ||
            (f.v[fn.a[0]].op != O_GADDR || f.v[fn.a[0]].sym->owner))
          break;
        if (key >= 0 && (call.sym != fn.sym || call.a.size() != fn.a.size() ||
                         !std::equal(call.a.begin() + 1, call.a.end(), fn.a.begin() + 1)))
          break;
        key = x.a[0];
        join = arm.term.t;
        call = fn;
        matches.push_back(x.a[1]);
        values.push_back(fn.a[0]);
        cases.push_back(t.f);
        previous = b;
        b = t.t;
      }
      int n = cases.size();
      if (n < 4 || b == join || join == start || join == 0 || b == 0) continue;
      auto &pr = f.b[join].preds;
      if ((int)pr.size() != n) continue;
      bool ok = true;
      for (int v : f.b[join].phis)
        if (f.v[v].op == O_PHI) {
          for (int i = 0; i < n; ++i) {
            int j = std::find(pr.begin(), pr.end(), cases[i]) - pr.begin();
            if (j >= n || !isk(f.v[v].a[j]) || kv(f.v[v].a[j]) != i) ok = false;
          }
        }
      if (!ok) continue;
      // The in-order search stops at the first match, preserving priority.
      int h = f.b.size(), l = h + 1, done = h + 2;
      f.b.resize(h + 3);
      auto &end = f.b[b].preds;
      std::replace(end.begin(), end.end(), previous, l);
      f.b[start].term = Term();
      f.b[start].term.k = T_JMP;
      f.b[start].term.t = h;
      f.b[h].preds = {start, l};
      // Both the key and the selected argument are ordinary data.
      int idx = f.add(h, O_PHI, {K(0), K(0)});
      auto lookup = [&](int blk, vector<int> &items) {
        Sym *data = M.fresh(".cases");
        data->defined = true;
        data->size = items.size();
        for (int id : items) data->init.push_back(InitWord{(uint16_t)f.v[id].imm, f.v[id].sym});
        int addr = f.add(blk, O_ADD, {idx, mkleaf(O_GADDR, 0, data)});
        return f.add(blk, O_LOAD, {addr});
      };
      int cmp = f.add(h, O_XOR, {key, lookup(h, matches)});
      f.b[h].term = {T_BR, cmp, l, done};
      int next = f.add(l, O_ADD, {idx, K(1)});
      f.v[idx].a[1] = next;
      f.b[l].preds = {h};
      f.b[l].term = {T_BR, f.add(l, O_XOR, {next, K(n)}), h, b};
      f.b[done].preds = {h};
      call.a[0] = lookup(done, values);
      f.add(done, O_CALL, call.a, 0, call.sym);
      f.b[done].term = {T_JMP, -1, join, -1};
      // Any live phis here select the ascending case number.
      f.b[join].preds = {done};
      for (int v : f.b[join].phis)
        if (f.v[v].op == O_PHI) f.v[v].a = {idx};
      changed = true;
      rewrite();
      return true;
    }
    return false;
  }

  void dce() {
    vector<char> live(f.v.size(), 0); vector<int> wl;
    auto mark = [&](int v) { if (!live[v]) { live[v] = 1; wl.push_back(v); } };
    for (auto &b : f.b) if (!b.dead) { for (int v : b.ins) if (f.v[v].op != O_NOP && !is_pure(f.v[v])) mark(v); if (b.term.c >= 0) mark(b.term.c); for (int x : b.term.vals) mark(x); }
    // A multiply in a loop can feed its high word back into itself.
    // Trace the two outputs independently so this cycle alone cannot
    // keep the high half live. The low product uses just the low inputs.
    auto wide_product = [](const Ins &i) {
      return i.op == O_CALL && i.pure && i.sym->name == "__mul32";
    };
    vector<char> high(f.v.size());
    while (!wl.empty()) {
      int v = wl.back();
      wl.pop_back();
      const Ins &i = f.v[v];
      if (wide_product(i)) {
        mark(i.a[0]);
        mark(i.a[2]);
        continue;
      }
      if (i.op == O_RES && wide_product(f.v[i.a[0]])) {
        const Ins &product = f.v[i.a[0]];
        high[i.a[0]] = true;
        mark(product.a[1]);
        mark(product.a[3]);
      }
      for (int a : i.a) mark(a);
    }
    for (auto &b : f.b) if (!b.dead) for (int v : b.ins) {
      Ins &i = f.v[v];
      if (live[v] && !high[v] && wide_product(i)) {
        i.op = O_MUL;
        i.a = {i.a[0], i.a[2]};
        i.imm = 0;
        i.sym = nullptr;
        i.pure = false;
        changed = true;
      }
    }
    for (auto &b : f.b) for (auto *l : {&b.phis, &b.ins}) {
      vector<int> n; for (int v : *l) if (live[v] && f.v[v].op != O_NOP) n.push_back(v); else { f.v[v].op = O_NOP; f.v[v].a.clear(); }
      if (n.size() != l->size()) { *l = n; }
    }
  }

  // ---- common subexpressions and memory ----
  pair<int, int> dec(int v) { if (f.v[v].op == O_ADD && isk(f.v[v].a[1])) return {f.v[v].a[0], sx16(kv(f.v[v].a[1]))}; if (f.v[v].op == O_GADDR) return {mkleaf(O_GADDR, 0, f.v[v].sym), sx16(f.v[v].imm)}; return {v, 0}; }
  bool alias(int p, int q) {
    auto a = dec(p), b = dec(q);
    if (a.first == b.first) return a.second == b.second;
    const Ins &x = f.v[a.first], &y = f.v[b.first];
    if (x.op == O_GADDR && y.op == O_GADDR) return false;
    if (x.op == O_CONST && y.op == O_GADDR && kv(a.first) >= 0x8000) return false;
    if (y.op == O_CONST && x.op == O_GADDR && kv(b.first) >= 0x8000) return false;
    return true;
  }
  typedef std::tuple<int, vector<int>, int, Sym *> Key;
  struct Mem { int first, second; Ins *i; };
  struct Env { map<Key, int> ex; vector<Mem> mem; };   // mem: address -> known content
  void cse() {
    count();
    vector<Env> env(f.b.size()); vector<char> have(f.b.size(), 0);
    vector<int> order = rpo();
    for (int b : order) {
      Env e;
      if (f.b[b].preds.size() == 1 && have[f.b[b].preds[0]] && f.b[f.b[b].preds[0]].depth == f.b[b].depth) e = env[f.b[b].preds[0]];
      vector<int> out;
      for (int v : f.b[b].ins) {
        Ins &i = f.v[v]; for (int &a : i.a) a = find(a);
        if (i.op == O_LOAD) {
          if (i.vol) { out.push_back(v); continue; }
          int hit = -1; for (auto &m : e.mem) if (m.first == i.a[0]) hit = m.second;
          if (hit >= 0) { replace(v, hit); i.op = O_NOP; continue; }
          e.mem.push_back({i.a[0], v, &i}); out.push_back(v); continue;
        }
        if (i.op == O_STORE) {
          vector<Mem> n; for (auto &m : e.mem) if (!alias(m.first, i.a[0]) || noalias(*m.i, i)) n.push_back(m);
          e.mem = n; if (!i.vol) e.mem.push_back({i.a[0], i.a[1], &i}); out.push_back(v); continue;
        }
        if ((i.op == O_CALL && !i.pure) || i.op == O_ICALL) { e.mem.clear(); out.push_back(v); continue; }
        if (i.op == O_RES && !f.v[i.a[0]].pure && 0) { out.push_back(v); continue; }
        if (i.op == O_PARAM || i.op == O_ASSUME) { out.push_back(v); continue; }
        Key k{(int)i.op, i.a, i.imm, i.sym}; auto it = e.ex.find(k);
        if (it != e.ex.end()) {
          // a carry chain must stay together
          if (carryused[v]) { out.push_back(v); continue; }
          replace(v, it->second); i.op = O_NOP; continue;
        }
        e.ex[k] = v; out.push_back(v);
      }
      f.b[b].ins = out;
      if (f.b[b].term.c >= 0) f.b[b].term.c = find(f.b[b].term.c);
      env[b] = e; have[b] = 1;
    }
    rewrite();
    dse();
  }
  void dse() {        // stores that are overwritten in the same block before anyone looks
    for (auto &B : f.b) {
      vector<int> over; vector<int> keep;
      for (size_t q = B.ins.size(); q-- > 0;) {
        int v = B.ins[q]; Ins &i = f.v[v];
        if (i.op == O_STORE && !i.vol) {
          if (std::count(over.begin(), over.end(), i.a[0])) { i.op = O_NOP; i.a.clear(); changed = true; continue; }
          over.push_back(i.a[0]);
        } else if (i.op == O_LOAD) { vector<int> n; for (int a : over) if (!alias(a, i.a[0])) n.push_back(a); over = n; }
        else if ((i.op == O_CALL && !i.pure) || i.op == O_ICALL) over.clear();
        keep.push_back(v);
      }
      std::reverse(keep.begin(), keep.end()); B.ins = keep;
    }
  }
  vector<int> rpo() {
    vector<int> out; vector<char> seen(f.b.size(), 0);
    std::function<void(int)> go = [&](int b) { seen[b] = 1; vector<int> s; succs(f.b[b].term, [&](int x) { s.push_back(x); }); for (size_t k = s.size(); k-- > 0;) if (!seen[s[k]]) go(s[k]); out.push_back(b); };
    go(0); std::reverse(out.begin(), out.end()); return out;
  }
};
} // namespace

void compute_preds(Func &) {}

void set_depths(Func &f) {
  int n = (int)f.b.size();
  // dominators (iterative), natural loops from back edges
  vector<int> order, idx(n, -1); vector<char> seen(n, 0);
  std::function<void(int)> go = [&](int b) { seen[b] = 1; succs(f.b[b].term, [&](int s) { if (!seen[s]) go(s); }); order.push_back(b); };
  go(0); std::reverse(order.begin(), order.end());
  for (size_t i = 0; i < order.size(); i++) idx[order[i]] = (int)i;
  vector<int> dom(n, -1); dom[0] = 0; bool ch = true;
  while (ch) {
    ch = false;
    for (int b : order) { if (b == 0) continue; int d = -1; for (int p : f.b[b].preds) if (idx[p] >= 0 && dom[p] >= 0) { if (d < 0) d = p; else { int x = d, y = p; while (x != y) { while (idx[x] > idx[y]) x = dom[x]; while (idx[y] > idx[x]) y = dom[y]; } d = x; } } if (d != dom[b]) { dom[b] = d; ch = true; } }
  }
  for (auto &b : f.b) b.depth = 0;
  map<int, set<int>> loops;
  for (int b : order) succs(f.b[b].term, [&](int h) {
    int x = b; while (x != h && x != 0) x = dom[x];
    if (x != h) return;
    set<int> &L = loops[h]; L.insert(h); vector<int> st; if (!L.count(b)) { L.insert(b); st.push_back(b); }
    while (!st.empty()) { int q = st.back(); st.pop_back(); for (int p : f.b[q].preds) if (idx[p] >= 0 && !L.count(p)) { L.insert(p); st.push_back(p); } }
  });
  for (auto &l : loops) for (int b : l.second) f.b[b].depth++;
}

void optimize(Func &f) {
  Opt o(f); o.floatleaves();
  for (int round = 0; round < 30; round++) {
    o.changed = false;
    o.peep(); o.dce(); o.cfg(); set_depths(f); o.cse(); o.dce();
    if (o.changed) continue;
    if (!O.maxsw || !O.opt) break;
    if (!o.sparse() && !o.equivalent() && !o.constant_switch() && !o.sink_common_tail()) break;
  }
  set_depths(f);
}

// ++ on a 32-bit word pair in memory: a call is much shorter
static void incmem(Func &f) {
  vector<int> n(f.v.size(), 0); for (auto &b : f.b) if (!b.dead) { for (auto *l : {&b.phis, &b.ins}) for (int v : *l) for (int a : f.v[v].a) n[a]++; if (b.term.c >= 0) n[b.term.c]++; for (int x : b.term.vals) n[x]++; }
  auto isk = [&](int v, int k) { return f.v[v].op == O_CONST && (f.v[v].imm & 0xffff) == k; };
  auto next = [&](int a, int b) { const Ins &x = f.v[a], &y = f.v[b]; if (y.op == O_ADD && y.a[0] == a && isk(y.a[1], 1)) return true; if (x.op == O_GADDR && y.op == O_GADDR) return x.sym == y.sym && y.imm == x.imm + 1; return x.op == O_ADD && y.op == O_ADD && x.a[0] == y.a[0] && f.v[x.a[1]].op == O_CONST && f.v[y.a[1]].op == O_CONST && f.v[y.a[1]].imm == f.v[x.a[1]].imm + 1; };
  for (auto &b : f.b) if (!b.dead) for (size_t k = 0; k < b.ins.size(); k++) {
    int s1 = b.ins[k]; if (f.v[s1].op != O_STORE || f.v[s1].vol) continue; int x = f.v[s1].a[1], a = f.v[s1].a[0]; if (f.v[x].op != O_ADD || !isk(f.v[x].a[1], 1) || n[x] != 2) continue;
    int l = f.v[x].a[0]; if (f.v[l].op != O_LOAD || f.v[l].vol || f.v[l].a[0] != a || n[l] != 1) continue;
    size_t j = k + 1; while (j < b.ins.size() && !(f.v[b.ins[j]].op == O_STORE)) j++; if (j >= b.ins.size()) continue;
    int s2 = b.ins[j], a1 = f.v[s2].a[0], y = f.v[s2].a[1]; if (f.v[s2].vol || f.v[y].op != O_ADDC || f.v[y].a[2] != x || !isk(f.v[y].a[1], 0) || n[y] != 1 || !next(a, a1)) continue;
    int h = f.v[y].a[0]; if (f.v[h].op != O_LOAD || f.v[h].vol || f.v[h].a[0] != a1 || n[h] != 1) continue;
    // Both reads must precede the stores in this block. A predecessor
    // may have changed memory after evaluating the original value.
    auto stop = b.ins.begin() + k;
    auto low = std::find(b.ins.begin(), stop, l), high = std::find(b.ins.begin(), stop, h);
    if (low == stop || high == stop) continue;
    bool ok = true;
    for (auto it = std::min(low, high); it != b.ins.begin() + j; ++it) {
      if (*it == l || *it == h || *it == s1) continue;
      const Ins &i = f.v[*it];
      if (!is_pure(i) || (it > stop && i.op == O_LOAD)) ok = false;
    }
    if (!ok) continue;
    Ins c; c.op = O_CALL; c.a = {a}; c.imm = 0; c.sym = libsym("__inc32"); c.blk = f.v[s1].blk; f.v[s1] = c; for (int v : {l, h, x, y, s2}) { f.v[v].op = O_NOP; f.v[v].a.clear(); }
  }
}

// Pair adjacent accesses of matching volatility in compact code.
// The helpers access the same addresses, low word first. Keep the call
// impure so no read or write can move across it. Only the address add
// may intervene, and both calls consume their arguments before memory.
static void pairmem(Func &f) {
  for (Block &b : f.b) if (!b.dead) for (size_t i = 0; i + 1 < b.ins.size(); ++i) {
    int first = b.ins[i];
    Ins &low = f.v[first];
    bool load = low.op == O_LOAD;
    if (!load && low.op != O_STORE) continue;
    size_t j = i + 1;
    if (f.v[b.ins[j]].op == O_ADD) ++j;
    if (j == b.ins.size()) continue;
    Ins &high = f.v[b.ins[j]];
    if (high.op != low.op || high.vol != low.vol) continue;
    int address = low.a[0];
    const Ins &base = f.v[address], &next = f.v[high.a[0]];
    bool adjacent = base.op == O_GADDR && next.op == O_GADDR &&
                    base.sym == next.sym && next.imm == base.imm + 1;
    if (base.op == O_ADD && next.op == O_ADD && base.a[0] == next.a[0]) {
      const Ins &x = f.v[base.a[1]], &y = f.v[next.a[1]];
      adjacent = x.op == O_CONST && y.op == O_CONST && y.imm == x.imm + 1;
    }
    if (!adjacent && !(next.op == O_ADD && next.a[0] == address &&
                       f.v[next.a[1]].op == O_CONST && f.v[next.a[1]].imm == 1)) continue;
    if (j > i + 1 && b.ins[i + 1] != high.a[0]) continue;
    if (load) {
      low = Ins{O_CALL, {address}, 2, libsym("__readpair"), low.vol, false, 0, low.blk};
      high = Ins{O_RES, {first}, 1, nullptr, false, false, 0, high.blk};
      // Keep the second result next to its producer even if the address
      // calculation remains live for another operation.
      if (j > i + 1) std::swap(b.ins[i + 1], b.ins[j]);
    } else {
      high = Ins{O_CALL, {high.a[1], low.a[1], address}, 0, libsym("__writepair"), low.vol, false, 0, high.blk};
      low = Ins();
    }
    i = j;
  }
}

// Shifts and multiplications become what the core has.
void lower(Func &f) {
  if (f.opt < 2) incmem(f);
  if (O.maxsw && O.opt) pairmem(f);
  for (size_t b = 0; b < f.b.size(); b++) {
    if (f.b[b].dead) continue;
    vector<int> old; old.swap(f.b[b].ins); vector<int> &out = f.b[b].ins;
    auto mk = [&](Op o, vector<int> a) { int v = f.add(-1, o, std::move(a)); f.v[v].blk = (int)b; out.push_back(v); return v; };
    auto K = [&](int c) { return f.add(-1, O_CONST, {}, c & 0xffff); };
    auto isk = [&](int v) { return f.v[v].op == O_CONST; };
    bool hot = f.b[b].depth > 0 || f.opt >= 2;
    for (int v : old) {
      Ins i = f.v[v];
      auto put = [&](Op o, vector<int> a) { f.v[v].op = o; f.v[v].a = std::move(a); out.push_back(v); };
      auto lib = [&](const char *n, vector<int> a) { f.v[v].op = O_CALL; f.v[v].a = std::move(a); f.v[v].imm = 1; f.v[v].sym = libsym(n); f.v[v].pure = true; out.push_back(v); };
      if (i.op == O_SHL || i.op == O_SHR || i.op == O_SAR) {
        int a = i.a[0];
        if (!isk(i.a[1])) { lib(i.op == O_SHL ? "__shl" : i.op == O_SHR ? "__shr" : "__sar", i.a); continue; }
        int k = f.v[i.a[1]].imm & 15;
        bool left = i.op == O_SHL;
        if (O.mul && left && k >= 2) { put(O_MULLO, {a, K(1 << k)}); continue; }
        if (O.mul && i.op == O_SHR && k >= 3) { put(O_MULHI, {a, K(1 << (16 - k))}); continue; }
        int lim = left ? (hot ? 4 : 2) : (hot ? 6 : 3);
        // All constant shift counts can share the same fall-through ladder.
        if (O.maxsw) lim = 1;
        if (f.opt >= 2) lim = left ? 8 : 15;
        if (i.op == O_SHR && k == 15) { put(O_LTS, {a, K(0)}); continue; }
        if (k > lim) { char n[16]; snprintf(n, sizeof n, "%s%d", left ? "__shl" : i.op == O_SHR ? "__shr" : "__sar", k); lib(n, {a}); continue; }
        Op one = left ? O_ADD : i.op == O_SHR ? O_SHR1 : O_SAR1;
        for (int s = 1; s < k; s++) a = left ? mk(one, {a, a}) : mk(one, {a});
        if (left) put(one, {a, a}); else put(one, {a});
        continue;
      }
      if (i.op == O_MUL) {
        int a = i.a[0];
        if (O.mul) { put(O_MULLO, i.a); continue; }
        if (isk(i.a[1])) {
          int k = f.v[i.a[1]].imm & 0xffff;
          // x * k as shifts and adds, or shifts and one subtraction
          int neg = (-k) & 0xffff; (void)neg;
          int n1 = __builtin_popcount(k), top = 31 - __builtin_clz(k);
          int cost = 2 * top + (n1 - 1) * 2, budget = f.opt >= 2 ? 40 : hot ? 14 : 8;
          int k2 = k + (k & -k); bool sub = false;      // k = 2^m - 2^l
          if (!(k2 & (k2 - 1)) && k2 < 0x10000 && n1 > 2) { sub = true; cost = 2 * (31 - __builtin_clz(k2)) + 2; }
          if (cost <= budget) {
            int res = -1, p = a;
            if (sub) {
              int lo = __builtin_ctz(k), hi = 31 - __builtin_clz(k2);
              for (int s = 0; s < lo; s++) p = mk(O_ADD, {p, p});
              int q = p; for (int s = lo; s < hi; s++) q = mk(O_ADD, {q, q});
              put(O_SUB, {q, p}); continue;
            }
            // Horner from the top bit: r = r + r (+ x)
            res = a;
            for (int s = top - 1; s >= 0; s--) {
              bool bit = k >> s & 1;
              if (s == 0 && !bit) { put(O_ADD, {res, res}); res = v; break; }
              res = mk(O_ADD, {res, res});
              if (bit) { if (s == 0) { put(O_ADD, {res, a}); res = v; } else res = mk(O_ADD, {res, a}); }
            }
            continue;
          }
        }
        // the loop in __mul runs once per bit of its second operand
        { Opt o(f); if (o.bits(i.a[0]) < o.bits(i.a[1])) std::swap(i.a[0], i.a[1]); }
        lib("__mul", i.a); continue;
      }
      out.push_back(v);
    }
  }
}

void cleanup(Func &f) { optimize(f); }

#include "loops.inc"
