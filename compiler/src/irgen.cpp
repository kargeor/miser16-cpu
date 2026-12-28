// miser16cc: typed AST (widcc front end) -> SSA form of 16-bit words.
#include "ir.hpp"
// the C headers that widcc.h uses, outside extern "C"
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <libgen.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
extern "C" {
#include "../fe/widcc.h"
}
#undef MAX
#undef MIN

[[noreturn]] static void err(Token *t, const char *m) { error_tok(t, (char *)"%s", m); }

struct Val { int lo = -1, hi = -1; };

namespace {
struct LV {
  bool isvar = false, vol = false, un = false;
  Obj *obj = nullptr;
  int off = 0;
  int addr = -1;
  Member *bf = nullptr;
};

struct Gen {
  Func &f;
  Obj *fn;
  int cur = -1;
  set<Obj *> inmem;
  map<Obj *, Sym *> frame;
  Sym *varargs = nullptr;
  map<Obj *, int> ptrparam;          // struct parameters arrive as an address
  map<pair<Obj *, int>, int> varid;
  vector<map<int, int>> def;         // per block: variable -> value
  vector<map<int, int>> incomplete;
  vector<char> sealed;
  vector<map<int,int>> dummy;
  map<string, int> labels;
  int retbuf = -1, vaptr = -1;
  int tmpvars = 1 << 20;

  Gen(Func &f, Obj *fn) : f(f), fn(fn) {}

  // ---- blocks and SSA construction (Braun et al.) ----
  int newblock(bool seal = false) {
    f.b.emplace_back(); def.emplace_back(); incomplete.emplace_back(); sealed.push_back(seal);
    return (int)f.b.size() - 1;
  }
  void addpred(int to, int from) { f.b[to].preds.push_back(from); }
  void jmp(int to) {
    if (f.b[cur].term.k != T_NONE) return;
    f.b[cur].term.k = T_JMP; f.b[cur].term.t = to; addpred(to, cur);
  }
  void br(int c, int t, int e) {
    if (f.b[cur].term.k != T_NONE) return;
    auto &ci = f.v[c];
    if (ci.op == O_CONST) { jmp(ci.imm ? t : e); return; }
    if (t == e) { jmp(t); return; }
    f.b[cur].term.k = T_BR; f.b[cur].term.c = c; f.b[cur].term.t = t; f.b[cur].term.f = e;
    addpred(t, cur); addpred(e, cur);
  }
  void start(int b) { cur = b; }
  void seal(int b) {
    if (sealed[b]) return;
    sealed[b] = 1;
    auto inc = incomplete[b];
    for (auto &kv : inc) addphiops(kv.first, kv.second);
  }
  int addphiops(int var, int phi) {
    int b = f.v[phi].blk;
    for (size_t i = 0; i < f.b[b].preds.size(); i++) {
      int p = f.b[b].preds[i];
      int x = readvar(p, var);
      f.v[phi].a.push_back(x);
    }
    return phi;
  }
  int readvar(int b, int var) {
    auto it = def[b].find(var);
    if (it != def[b].end()) return it->second;
    int val;
    if (!sealed[b]) {
      val = f.add(b, O_PHI); incomplete[b][var] = val;
    } else if (f.b[b].preds.empty()) {
      val = f.add(b, O_CONST, {}, 0);            // never written: any value will do
    } else if (f.b[b].preds.size() == 1) {
      val = readvar(f.b[b].preds[0], var);
    } else {
      val = f.add(b, O_PHI); def[b][var] = val; addphiops(var, val);
    }
    def[b][var] = val;
    return val;
  }
  void writevar(int b, int var, int val) { def[b][var] = val; }
  int vid(Obj *o, int w) {
    auto k = std::make_pair(o, w); auto it = varid.find(k);
    if (it != varid.end()) return it->second;
    int n = (int)varid.size(); varid[k] = n; return n;
  }

  // ---- small helpers ----
  int K(int c) { return f.add(cur, O_CONST, {}, c & 0xffff); }
  int op(Op o, int a) { return f.add(cur, o, {a}); }
  int op(Op o, int a, int b) { return f.add(cur, o, {a, b}); }
  bool isk(int v) { return f.v[v].op == O_CONST; }
  int kval(int v) { return f.v[v].imm; }
  vector<int> call(const char *lib, vector<int> args, int nres, bool pure = true) {
    int c = f.add(cur, O_CALL, args, nres, libsym(lib));
    f.v[c].pure = pure;
    vector<int> r;
    if (nres) r.push_back(c);
    if (nres > 1) r.push_back(f.add(cur, O_RES, {c}, 1));
    return r;
  }
  int addoff(int a, int k) { return k ? op(O_ADD, a, K(k)) : a; }

  Sym *globalsym(Obj *o) {
    static map<Obj *, Sym *> local;
    if (o->is_static) {
      auto &s = local[o];
      if (!s) s = M.fresh(o->name);
      s->is_static = true;
      return s;
    }
    return M.get(o->name);
  }
  int framaddr(Obj *o) {
    auto &s = frame[o];
    if (!s) { s = M.fresh(f.name + "." + (o->name ? o->name : "tmp")); s->owner = &f; s->size = std::max(1, o->ty->size); s->defined = true; f.frame.push_back(s); }
    return f.add(cur, O_GADDR, {}, 0, s);
  }

  // ---- which locals must live in memory ----
  static bool has_array(Type *t) {
    if (t->kind == TY_ARRAY) return true;
    if (t->kind == TY_STRUCT || t->kind == TY_UNION) {
      if (t->kind == TY_UNION) return true;       // members overlap: keep it simple
      for (Member *m = t->members; m; m = m->next) if (m->is_bitfield || has_array(m->ty)) return true;
    }
    return false;
  }
  static Node *root(Node *n) { while (n->kind == ND_MEMBER) n = n->lhs; return n; }
  void mark(Node *n) { n = root(n); if (n->kind == ND_VAR && n->var->is_local) inmem.insert(n->var); }
  void scan(Node *n) {
    if (!n) return;
    for (; n; n = n->next) {
      switch (n->kind) {
      case ND_ADDR: mark(n->lhs); break;
      case ND_VAR:
        if (n->var->is_local) {
          Type *t = n->var->ty;
          if (t->is_volatile || t->kind == TY_ARRAY || t->kind == TY_VLA || t->size > 8 || has_array(t)) inmem.insert(n->var);
        }
        return_check(n); continue;
      case ND_RETURN:
        if (n->lhs && isagg(n->lhs->ty)) mark(n->lhs);
        break;
      case ND_FUNCALL:
        for (Obj *a = n->args; a; a = a->param_next) {
          scan(a->arg_expr);
          if (isagg(a->ty)) { inmem.insert(a); }
        }
        if (n->ret_buffer) inmem.insert(n->ret_buffer);
        break;
      default: break;
      }
      scan(n->lhs); scan(n->rhs); scan(n->cond); scan(n->then); scan(n->els); scan(n->init); scan(n->inc); scan(n->body);
    }
  }
  void return_check(Node *) {}
  static bool isagg(Type *t) { return t->kind == TY_STRUCT || t->kind == TY_UNION; }

  // ---- lvalues ----
  LV lval(Node *n) {
    LV l;
    switch (n->kind) {
    case ND_VAR: {
      Obj *o = n->var;
      l.vol = n->ty->is_volatile || o->ty->is_volatile;
      if (o->is_local && !inmem.count(o)) { l.isvar = true; l.obj = o; return l; }
      auto pp = ptrparam.find(o);
      if (pp != ptrparam.end()) { l.addr = readvar(cur, pp->second); return l; }
      if (o->is_local) { l.addr = framaddr(o); return l; }
      if (o->is_tls) err(n->tok, "thread-local variables are not supported");
      l.addr = f.add(cur, o->ty->kind == TY_FUNC ? O_FADDR : O_GADDR, {}, 0, globalsym(o));
      return l;
    }
    case ND_MEMBER: {
      l = lval(n->lhs);
      l.off += n->member->offset; l.un |= n->lhs->ty->kind == TY_UNION;
      l.vol |= n->ty->is_volatile || n->lhs->ty->is_volatile;
      if (n->member->is_bitfield) {
        if (n->member->ty->size != 1) err(n->tok, "bit-fields of a 32-bit type are not supported");
        l.bf = n->member;
      }
      return l;
    }
    case ND_DEREF: l.addr = expr(n->lhs).lo; l.vol = n->ty->is_volatile; return l;
    case ND_CHAIN: case ND_COMMA: expr(n->lhs); return lval(n->rhs);
    case ND_FUNCALL: if (isagg(n->ty)) { l.addr = expr(n).lo; return l; } break;
    case ND_ASSIGN: case ND_COND: case ND_STMT_EXPR: if (isagg(n->ty)) { l.addr = expr(n).lo; return l; } break;
    default: break;
    }
    err(n->tok, "not an lvalue");
  }
  uint8_t tc = 0;
  uint8_t tclass(Type *t) { if (t->base) return t->kind == TY_PTR ? 3 : 0; if (t->kind == TY_CHAR || t->kind == TY_PCHAR || t->kind == TY_BOOL || !(is_integer(t) || t->kind == TY_ENUM)) return 0; return t->size == 2 ? 2 : 1; }
  struct Tc { uint8_t &r, o; Tc(uint8_t &r, uint8_t n) : r(r), o(r) { r = n; } ~Tc() { r = o; } };
  int ldw(const LV &l, int w) {
    if (l.isvar) return readvar(cur, vid(l.obj, l.off + w));
    int v = f.add(cur, O_LOAD, {addoff(l.addr, l.off + w)}); f.v[v].vol = l.vol; f.v[v].tc = l.un ? 0 : tc; return v;
  }
  void stw(const LV &l, int w, int x) {
    if (l.isvar) { writevar(cur, vid(l.obj, l.off + w), x); return; }
    int a = addoff(l.addr, l.off + w);
    int v = f.add(cur, O_STORE, {a, x}); f.v[v].vol = l.vol; f.v[v].tc = l.un ? 0 : tc;
  }
  int lvaddr(const LV &l, Token *t) {
    if (l.isvar) err(t, "internal: address of a register variable");
    return addoff(l.addr, l.off);
  }
  int shl(int a, int k) { return k ? op(O_SHL, a, K(k)) : a; }
  int shr(int a, int k, bool sg) { return k ? op(sg ? O_SAR : O_SHR, a, K(k)) : a; }
  Val load(const LV &l, Type *ty) {
    Tc g(tc, tclass(ty));
    if (l.bf) {
      int x = ldw(l, 0); Member *m = l.bf;
      if (m->ty->is_unsigned) { x = shr(x, m->bit_offset, false); if (m->bit_width < 16) x = op(O_AND, x, K((1 << m->bit_width) - 1)); }
      else x = shr(shl(x, 16 - m->bit_width - m->bit_offset), 16 - m->bit_width, true);
      return {x, -1};
    }
    Val v; v.lo = ldw(l, 0); if (opt_char8 && ty->kind == TY_CHAR && ty->is_unsigned && f.v[v.lo].op == O_LOAD) f.v[v.lo].imm = 0xff; if (ty->size == 2 && !ty->base) v.hi = ldw(l, 1);
    return v;
  }
  Val store(const LV &l, Val x, Type *ty) {
    Tc g(tc, tclass(ty));
    if (l.bf) {
      Member *m = l.bf; int mask = m->bit_width >= 16 ? 0xffff : (1 << m->bit_width) - 1;
      int old = ldw(l, 0);
      int nv = m->bit_width >= 16 ? x.lo : op(O_AND, x.lo, K(mask));
      int w = op(O_OR, op(O_AND, old, K(~(mask << m->bit_offset))), shl(nv, m->bit_offset));
      stw(l, 0, w);
      if (!m->ty->is_unsigned) nv = shr(shl(nv, 16 - m->bit_width), 16 - m->bit_width, true);
      return {nv, -1};
    }
    stw(l, 0, x.lo); if (ty->size == 2 && !ty->base) stw(l, 1, x.hi);
    return x;
  }
  void copyagg(const LV &d, const LV &s, int n, Token *) {
    if (n > 8 && !d.vol && !s.vol && !d.isvar && !s.isvar) {
      int c = f.add(cur, O_CALL, {addoff(d.addr, d.off), addoff(s.addr, s.off), K(n)}, 0, libsym(O.has_a ? "__copy" : "__copyc")); (void)c;
      return;
    }
    vector<int> t; for (int i = 0; i < n; i++) t.push_back(ldw(s, i));
    for (int i = 0; i < n; i++) stw(d, i, t[i]);
  }

  // ---- 32-bit arithmetic ----
  Val add32(Val a, Val b) { int lo = op(O_ADD, a.lo, b.lo); return {lo, f.add(cur, O_ADDC, {a.hi, b.hi, lo})}; }
  Val sub32(Val a, Val b) { int lo = op(O_SUB, a.lo, b.lo); return {lo, f.add(cur, O_SUBC, {a.hi, b.hi, lo})}; }
  Val r2(vector<int> r) { return {r[0], r[1]}; }
  Val shift32(NodeKind k, Val a, int n) {
    if (isk(n)) {
      int s = kval(n) & 31;
      if (s == 0) return a;
      if (k == ND_SHL) {
        if (s == 1) return add32(a, a);
        if (s >= 16) return {K(0), shl(a.lo, s - 16)};
      } else if (k == ND_SHR) {
        if (s >= 16) return {shr(a.hi, s - 16, false), K(0)};
      } else if (s >= 16) return {shr(a.hi, s - 16, true), signword(a.hi)};
      if (s == 1) {
        // Move bit 0 of the high word into bit 15 of the low word.
        // The mask is all ones for an even high word, zero for an odd one.
        // Using 0x7fff avoids the three-word literal needed for 0x8000.
        int bit = op(O_AND, a.hi, K(1));
        int mask = op(O_ADD, bit, K(0xffff));
        int incoming = op(O_NOT, op(O_OR, mask, K(0x7fff)));
        int low = op(O_OR, shr(a.lo, 1, false), incoming);
        return {low, shr(a.hi, 1, k != ND_SHR)};
      }
      n = K(s);
    }
    return r2(call(k == ND_SHL ? "__shl32" : k == ND_SHR ? "__shr32" : "__sar32", {a.lo, a.hi, n}, 2));
  }
  int signword(int x) { return call("__sext", {x}, 1)[0]; }

  static bool is32(Type *t) { return t->size == 2 && !t->base && (is_integer(t) || t->kind == TY_ENUM); }

  Val cast(Val v, Type *from, Type *to, Token *tok) {
    if (to->kind == TY_VOID) return {};
    if (to->kind == TY_BOOL) {
      int x = is32(from) ? op(O_OR, v.lo, v.hi) : v.lo;
      return {op(O_NEZ, x), -1};
    }
    if (isagg(to) || isagg(from)) { if (isagg(to) && isagg(from)) return v; err(tok, "invalid cast"); }
    if (is32(to)) {
      if (is32(from)) return v;
      if (from->is_unsigned || from->base || from->kind == TY_BOOL) return {v.lo, K(0)};
      if (isk(v.lo)) return {v.lo, K(kval(v.lo) & 0x8000 ? 0xffff : 0)};
      return {v.lo, signword(v.lo)};
    }
    if (opt_char8 && (to->kind == TY_CHAR || to->kind == TY_PCHAR)) {
      if (from->kind == to->kind && from->is_unsigned == to->is_unsigned) return {v.lo, -1};
      int x = op(O_AND, v.lo, K(0xff));
      if (!to->is_unsigned) x = op(O_ADD, op(O_XOR, x, K(0x80)), K(-0x80));
      return {x, -1};
    }
    return {v.lo, -1};
  }

  // ---- expressions ----
  void condbr(Node *n, int T, int F) {
    while (n->kind == ND_CAST && n->ty->kind == TY_BOOL) n = n->lhs;
    switch (n->kind) {
    case ND_NOT: condbr(n->lhs, F, T); return;
    case ND_LOGAND: { int m = newblock(); condbr(n->lhs, m, F); seal(m); start(m); condbr(n->rhs, T, F); return; }
    case ND_LOGOR: { int m = newblock(); condbr(n->lhs, T, m); seal(m); start(m); condbr(n->rhs, T, F); return; }
    case ND_CHAIN: case ND_COMMA: expr(n->lhs); condbr(n->rhs, T, F); return;
    case ND_EQ: case ND_NE: {
      Val a = expr(n->lhs), b = expr(n->rhs); int x = op(O_XOR, a.lo, b.lo);
      if (is32(n->lhs->ty)) x = op(O_OR, x, op(O_XOR, a.hi, b.hi));
      if (n->kind == ND_EQ) br(simp(x), F, T); else br(simp(x), T, F);
      return;
    }
    case ND_LT: case ND_GE: case ND_GT: case ND_LE: {
      bool sw; int c = less(n, sw);
      if (sw) br(simp(c), F, T); else br(simp(c), T, F);
      return;
    }
    default: {
      Val v = expr(n); int c = v.lo;
      if (is32(n->ty)) c = op(O_OR, v.lo, v.hi);
      br(simp(c), T, F);
    }
    }
  }
  // Fold a branch condition whose operands are constants, so that dead code is never generated.
  int simp(int c) {
    Ins i = f.v[c];
    if (i.a.size() == 2 && isk(i.a[0]) && isk(i.a[1])) {
      int a = kval(i.a[0]), b = kval(i.a[1]);
      switch (i.op) {
      case O_XOR: return K(a ^ b); case O_OR: return K(a | b); case O_LTU: return K(a < b); case O_LTS: return K(sx16(a) < sx16(b));
      default: break;
      }
    }
    return c;
  }
  // Returns the value of a < b (after swapping operands for > and <=); neg: the wanted result is its opposite.
  int less(Node *n, bool &neg) {
    Val a = expr(n->lhs), b = expr(n->rhs);
    Type *t = n->lhs->ty; bool u = t->is_unsigned || t->base;
    if (n->kind == ND_GT || n->kind == ND_LE) std::swap(a, b);
    neg = n->kind == ND_LE || n->kind == ND_GE;
    if (is32(t) && !u && isk(b.lo) && isk(b.hi) && !kval(b.lo) && !kval(b.hi)) return op(O_LTS, a.hi, b.hi);
    if (is32(t)) return call(u ? "__ltu32" : "__lts32", {a.lo, a.hi, b.lo, b.hi}, 1)[0];
    return op(u ? O_LTU : O_LTS, a.lo, b.lo);
  }

  Val select(Node *n, Type *ty) {      // value of && || ?: through control flow
    int T = newblock(), F = newblock(), J = newblock();
    int v0 = tmpvars++, v1 = tmpvars++;
    condbr(n->kind == ND_COND ? n->cond : n, T, F);
    seal(T); seal(F);
    bool agg = ty && isagg(ty), vd = !ty || ty->kind == TY_VOID, w = !vd && !agg && is32(ty);
    start(T);
    if (n->kind == ND_COND) { Val v = agg ? Val{lvaddr(lval(n->then), n->tok), -1} : expr(n->then); if (!vd) { writevar(cur, v0, v.lo); if (w) writevar(cur, v1, v.hi); } }
    else writevar(cur, v0, K(1));
    jmp(J);
    start(F);
    if (n->kind == ND_COND) { Val v = agg ? Val{lvaddr(lval(n->els), n->tok), -1} : expr(n->els); if (!vd) { writevar(cur, v0, v.lo); if (w) writevar(cur, v1, v.hi); } }
    else writevar(cur, v0, K(0));
    jmp(J);
    seal(J); start(J);
    if (vd) return {};
    Val r; r.lo = readvar(J, v0); if (w) r.hi = readvar(J, v1);
    return r;
  }

  Val expr(Node *n) {
    Type *ty = n->ty;
    switch (n->kind) {
    case ND_NULL_EXPR: return {};
    case ND_NUM: { Val v; v.lo = K((int)n->val); if (is32(ty)) v.hi = K((int)(n->val >> 16)); return v; }
    case ND_POS: return expr(n->lhs);
    case ND_NEG: {
      Val a = expr(n->lhs);
      if (is32(ty)) return sub32({K(0), K(0)}, a);
      return {op(O_SUB, K(0), a.lo), -1};
    }
    case ND_VAR:
      if (ty->kind == TY_ARRAY || ty->kind == TY_FUNC || isagg(ty)) { LV l = lval(n); return {lvaddr(l, n->tok), -1}; }
      return load(lval(n), ty);
    case ND_MEMBER: case ND_DEREF: {
      LV l = lval(n);
      if (ty->kind == TY_ARRAY || ty->kind == TY_FUNC || isagg(ty)) return {lvaddr(l, n->tok), -1};
      return load(l, ty);
    }
    case ND_ADDR:
      if (n->lhs->kind == ND_DEREF) return expr(n->lhs->lhs);
      return {lvaddr(lval(n->lhs), n->tok), -1};
    case ND_ASSIGN: {
      if (isagg(ty)) {
        LV s = lval(n->rhs), d = lval(n->lhs);
        copyagg(d, s, ty->size, n->tok);
        if (d.isvar) { Val r; r.lo = K(0); return r; }
        return {lvaddr(d, n->tok), -1};
      }
      // Evaluate the address first only when that matters for order; the value may contain calls.
      LV d; bool late = root(n->lhs)->kind == ND_VAR;
      if (!late) d = lval(n->lhs);
      Val v = expr(n->rhs);
      if (late) d = lval(n->lhs);
      return store(d, v, ty);
    }
    case ND_STMT_EXPR: {
      Val r;
      for (Node *s = n->body; s; s = s->next) {
        if (!s->next && s->kind == ND_EXPR_STMT) { r = expr(s->lhs); } else stmt(s);
      }
      return r;
    }
    case ND_CHAIN: case ND_COMMA: expr(n->lhs); return expr(n->rhs);
    case ND_CAST: {
      Node *l = n->lhs;
      if (ty->kind == TY_BOOL && (l->kind == ND_LOGAND || l->kind == ND_LOGOR || l->kind == ND_NOT)) return expr(l);
      Val v = expr(l); if (n->is_index && v.hi >= 0 && !isk(v.hi)) f.add(cur, O_ASSUME, {v.hi});
      return cast(v, l->ty, ty, n->tok);
    }
    case ND_MEMZERO: {
      Type *t = n->var->ty;
      LV l; Node vn = {}; vn.kind = ND_VAR; vn.var = n->var; vn.ty = t; vn.tok = n->tok; l = lval(&vn);
      if (l.isvar || t->size <= 3) { for (int i = 0; i < t->size; i++) stw(l, i, K(0)); }
      else f.add(cur, O_CALL, {l.addr, K(t->size)}, 0, libsym("__zero"));
      return {};
    }
    case ND_COND: return select(n, ty);
    case ND_LOGAND: case ND_LOGOR: return select(n, ty);
    case ND_NOT: {
      Node *l = n->lhs; while (l->kind == ND_CAST && l->ty->kind == TY_BOOL) l = l->lhs;
      if (l->kind == ND_LOGAND || l->kind == ND_LOGOR) return {op(O_EQZ, expr(l).lo), -1};
      Val v = expr(l); return {op(O_EQZ, is32(l->ty) ? op(O_OR, v.lo, v.hi) : v.lo), -1};
    }
    case ND_BITNOT: { Val a = expr(n->lhs); Val r; r.lo = op(O_NOT, a.lo); if (is32(ty)) r.hi = op(O_NOT, a.hi); return r; }
    case ND_FUNCALL: return funcall(n);
    case ND_LABEL_VAL: err(n->tok, "labels as values are not supported");
    case ND_ALLOCA: err(n->tok, "alloca and variable-length arrays are not supported");
    case ND_VA_START: {
      if (vaptr < 0) err(n->tok, "va_start in a function without variable arguments");
      store(lval(n->lhs), {readvar(cur, vaptr), -1}, n->lhs->ty); return {};
    }
    case ND_VA_COPY: { Val v = expr(n->rhs); store(lval(n->lhs), v, n->lhs->ty); return {}; }
    case ND_VA_ARG: {
      LV ap = lval(n->lhs); int p = load(ap, n->lhs->ty).lo;
      Type *t = n->var->ty; LV s; s.addr = p; LV d;
      Node vn = {}; vn.kind = ND_VAR; vn.var = n->var; vn.ty = t; vn.tok = n->tok; d = lval(&vn);
      for (int i = 0; i < t->size; i++) stw(d, i, ldw(s, i));
      store(ap, {addoff(p, t->size), -1}, n->lhs->ty);
      return {};
    }
    default: break;
    }
    // binary operators
    Type *lt = n->lhs->ty; bool w = is32(lt), u = lt->is_unsigned || lt->base;
    switch (n->kind) {
    case ND_SHL: case ND_SHR: case ND_SAR: {
      Val a = expr(n->lhs); Val b = expr(n->rhs);
      if (w) return shift32(n->kind, a, b.lo);
      return {op(n->kind == ND_SHL ? O_SHL : n->kind == ND_SHR ? O_SHR : O_SAR, a.lo, b.lo), -1};
    }
    case ND_LT: case ND_LE: case ND_GT: case ND_GE: {
      bool neg; int c = less(n, neg); return {neg ? op(O_EQZ, c) : c, -1};
    }
    default: break;
    }
    Val a = expr(n->lhs), b = expr(n->rhs);
    switch (n->kind) {
    case ND_EQ: case ND_NE: {
      int x = op(O_XOR, a.lo, b.lo); if (w) x = op(O_OR, x, op(O_XOR, a.hi, b.hi));
      return {op(n->kind == ND_EQ ? O_EQZ : O_NEZ, x), -1};
    }
    case ND_ADD: return w ? add32(a, b) : Val{op(O_ADD, a.lo, b.lo), -1};
    case ND_SUB: return w ? sub32(a, b) : Val{op(O_SUB, a.lo, b.lo), -1};
    case ND_BITAND: case ND_BITOR: case ND_BITXOR: {
      Op o = n->kind == ND_BITAND ? O_AND : n->kind == ND_BITOR ? O_OR : O_XOR;
      Val r; r.lo = op(o, a.lo, b.lo); if (w) r.hi = op(o, a.hi, b.hi); return r;
    }
    case ND_MUL: {
      if (!w) return {op(O_MUL, a.lo, b.lo), -1};
      // 16 x 16 -> 32 when both sides were just widened
      auto zext = [&](Node *m) { return m->kind == ND_CAST && !is32(m->lhs->ty) && (m->lhs->ty->is_unsigned || m->lhs->ty->base); };
      auto small = [&](Val v) { return isk(v.hi) && kval(v.hi) == 0; };
      if ((zext(n->lhs) || small(a)) && (zext(n->rhs) || small(b))) return r2(call("__umul32", {a.lo, b.lo}, 2));
      auto sext = [&](Node *m, Val v) { return (m->kind == ND_CAST && !is32(m->lhs->ty) && !m->lhs->ty->is_unsigned && !m->lhs->ty->base) || (isk(v.lo) && isk(v.hi) && kval(v.hi) == (kval(v.lo) & 0x8000 ? 0xffff : 0)); };
      if (sext(n->lhs, a) && sext(n->rhs, b)) return r2(call("__smul32", {a.lo, b.lo}, 2));
      return r2(call("__mul32", {a.lo, a.hi, b.lo, b.hi}, 2));
    }
    case ND_DIV: case ND_MOD: {
      bool d = n->kind == ND_DIV;
      if (w && isk(b.lo) && isk(b.hi) && !kval(b.lo) && kval(b.hi) == 1) {
        // Split at the word boundary. Signed division rounds toward zero,
        // so a negative dividend with a nonzero low word needs a correction.
        if (u) return {d ? a.hi : a.lo, K(0)};
        int adjust = op(O_AND, op(O_LTS, a.hi, K(0)), op(O_NEZ, a.lo));
        if (!d) return {a.lo, op(O_SUB, K(0), adjust)};
        int quotient = op(O_ADD, a.hi, adjust);
        return {quotient, signword(quotient)};
      }
      if (w) return r2(call(u ? (d ? "__udiv32" : "__umod32") : (d ? "__sdiv32" : "__smod32"), {a.lo, a.hi, b.lo, b.hi}, 2));
      if (isk(b.lo)) {
        int k = kval(b.lo);
        if (u && k && !(k & (k - 1))) {
          int s = 0; while ((1 << s) < k) s++;
          return {d ? shr(a.lo, s, false) : op(O_AND, a.lo, K(k - 1)), -1};
        }
        if (k == 1) return {d ? a.lo : K(0), -1};
        if (!u && k < 0x8000 && k && !(k & (k - 1)) && n->lhs->kind == ND_SUB && n->lhs->lhs->kind == ND_CAST && n->lhs->lhs->lhs->ty->base && d) {
          int s = 0; while ((1 << s) < k) s++;       // pointer difference: exact
          return {shr(a.lo, s, true), -1};
        }
      }
      return {call(u ? (d ? "__udiv" : "__umod") : (d ? "__sdiv" : "__smod"), {a.lo, b.lo}, 1)[0], -1};
    }
    default: break;
    }
    err(n->tok, "invalid expression");
  }

  Val funcall(Node *n) {
    Type *ft = n->lhs->ty; if (ft->kind == TY_PTR) ft = ft->base;
    Node *callee = n->lhs;
    while (callee->kind == ND_DEREF && callee->ty->kind == TY_FUNC) callee = callee->lhs;
    bool direct = callee->kind == ND_VAR && callee->var->ty->kind == TY_FUNC;
    if (direct && !strcmp(callee->var->name, "alloca")) err(n->tok, "alloca is not supported");
    if (direct && !strcmp(callee->var->name, "__mulhu")) {      // intrinsic: high half of an unsigned product
      Val a = expr(n->args->arg_expr), b = expr(n->args->param_next->arg_expr);
      if (O.mul) return {op(O_MULHI, a.lo, b.lo), -1};
      return {r2(call("__umul32", {a.lo, b.lo}, 2)).hi, -1};
    }
    int fp = direct ? -1 : expr(callee).lo;
    vector<int> args; vector<Val> vals; vector<Obj *> objs;
    int nfixed = 0; if (ft->is_variadic) for (Obj *p = ft->param_list; p; p = p->param_next) nfixed++;
    for (Obj *a = n->args; a; a = a->param_next) {
      if (isagg(a->ty)) {
        LV s = lval(a->arg_expr); LV d; d.addr = framaddr(a);
        copyagg(d, s, a->ty->size, n->tok);
        vals.push_back({d.addr, -1});
      } else vals.push_back(expr(a->arg_expr));
      objs.push_back(a);
    }
    if (n->ret_buffer) args.push_back(framaddr(n->ret_buffer));
    int i = 0, vsz = 0; LV vb;
    if (ft->is_variadic) {
      for (size_t k = nfixed; k < objs.size(); k++) vsz += objs[k]->ty->size;
      // All arguments, including nested calls, have been evaluated.
      // Only one variadic argument area is live per caller activation.
      if (!vsz) vb.addr = K(0);
      else {
        if (!varargs) {
          varargs = M.fresh(f.name + ".args");
          varargs->owner = &f;
          varargs->defined = true;
          f.frame.push_back(varargs);
        }
        varargs->size = std::max(varargs->size, vsz);
        vb.addr = f.add(cur, O_GADDR, {}, 0, varargs);
      }
    }
    int vo = 0;
    for (size_t k = 0; k < objs.size(); k++, i++) {
      Type *t = objs[k]->ty; Val v = vals[k];
      if (ft->is_variadic && (int)k >= nfixed) {
        if (isagg(t)) { LV s; s.addr = v.lo; LV d = vb; d.off = vo; copyagg(d, s, t->size, n->tok); }
        else { stw(vb, vo, v.lo); if (is32(t)) stw(vb, vo + 1, v.hi); }
        vo += t->size; continue;
      }
      args.push_back(v.lo); if (!isagg(t) && is32(t)) args.push_back(v.hi);
    }
    if (ft->is_variadic) args.push_back(vb.addr);
    if (args.size() > 14) err(n->tok, "too many arguments (at most 14 words)");
    int nres = n->ret_buffer || n->ty->kind == TY_VOID ? 0 : is32(n->ty) ? 2 : 1;
    int c;
    if (direct) c = f.add(cur, O_CALL, args, nres, globalsym(callee->var));
    else { args.push_back(fp); c = f.add(cur, O_ICALL, args, nres); }
    if (n->ret_buffer) return {framaddr(n->ret_buffer), -1};
    Val r; if (nres) r.lo = c; if (nres > 1) r.hi = f.add(cur, O_RES, {c}, 1);
    return r;
  }

  // ---- statements ----
  int label(const char *s) { auto it = labels.find(s); if (it != labels.end()) return it->second; int b = newblock(); labels[s] = b; return b; }
  void dead() { int b = newblock(true); start(b); }
  void stmt(Node *n) {
    switch (n->kind) {
    case ND_IF: {
      int T = newblock(), F = n->els ? newblock() : -1, J = newblock();
      condbr(n->cond, T, n->els ? F : J);
      seal(T); start(T); stmt(n->then); jmp(J);
      if (n->els) { seal(F); start(F); stmt(n->els); jmp(J); }
      seal(J); start(J); return;
    }
    case ND_FOR: {
      if (n->init) stmt(n->init);
      int H = newblock(), B = newblock(), C = label(n->cont_label), X = label(n->brk_label);
      jmp(H); start(H);
      if (n->cond) condbr(n->cond, B, X); else jmp(B);
      seal(B); start(B); stmt(n->then); jmp(C);
      seal(C); start(C); if (n->inc) expr(n->inc);
      jmp(H); seal(H); seal(X); start(X); return;
    }
    case ND_DO: {
      int B = newblock(), C = label(n->cont_label), X = label(n->brk_label);
      jmp(B); start(B); stmt(n->then); jmp(C);
      seal(C); start(C); condbr(n->cond, B, X); seal(B); seal(X); start(X); return;
    }
    case ND_SWITCH: genswitch(n); return;
    case ND_CASE: { int b = label(n->label); jmp(b); start(b); if (n->lhs) stmt(n->lhs); return; }
    case ND_BLOCK: for (Node *s = n->body; s; s = s->next) stmt(s); return;
    case ND_GOTO: jmp(label(n->unique_label)); dead(); return;
    case ND_LABEL: { int b = label(n->unique_label); jmp(b); start(b); if (n->lhs) stmt(n->lhs); return; }
    case ND_RETURN: {
      vector<int> r;
      if (n->lhs) {
        Type *t = n->lhs->ty;
        if (isagg(t)) { LV s = lval(n->lhs); LV d; d.addr = readvar(cur, retbuf); copyagg(d, s, t->size, n->tok); }
        else { Val v = expr(n->lhs); if (t->kind != TY_VOID) { r.push_back(v.lo); if (is32(t)) r.push_back(v.hi); } }
      }
      ret(r); dead(); return;
    }
    case ND_EXPR_STMT: expr(n->lhs); return;
    case ND_ASM: err(n->tok, "asm is only supported as the whole body of a function: int f(int a) { asm(\"...\"); }");
    case ND_GOTO_EXPR: err(n->tok, "computed goto is not supported");
    default: err(n->tok, "invalid statement");
    }
  }
  void ret(vector<int> r) {
    if (f.b[cur].term.k != T_NONE) return;
    while ((int)r.size() < f.nret) r.push_back(K(0));
    f.b[cur].term.k = T_RET; f.b[cur].term.vals = r;
  }
  void genswitch(Node *n) {
    Val x = expr(n->cond); bool w = is32(n->cond->ty), u = n->cond->ty->is_unsigned;
    int X = label(n->brk_label), D = n->default_case ? label(n->default_case->label) : X;
    vector<Node *> cs; for (Node *c = n->case_next; c; c = c->case_next) cs.push_back(c);
    std::reverse(cs.begin(), cs.end());
    // Dense switches become a jump table: x + base goes to R and a return jumps into a row of jmps.
    long lo = 0, hi = 0, cnt = 0; bool first = true;
    for (Node *c : cs) { if (first || c->begin < lo) lo = c->begin; if (first || c->end > hi) hi = c->end; first = false; cnt += c->end - c->begin + 1; }
    if (!w && cnt >= 6 && hi - lo + 1 <= cnt + cnt / 2 && hi - lo < 256) {
      int range = (int)(hi - lo + 1);
      int T = newblock();
      int idx = lo ? op(O_ADD, x.lo, K((int)-lo)) : x.lo;
      br(op(O_LTU, idx, K(range)), T, D);
      seal(T); start(T);
      vector<int> tb(range, D);
      for (Node *c : cs) for (long v = c->begin; v <= c->end; v++) tb[v - lo] = label(c->label);
      Term &t = f.b[cur].term; t.k = T_TABLE; t.c = idx; t.tbl = tb;
      set<int> su(tb.begin(), tb.end());
      for (int s : su) addpred(s, cur);
    } else {
      for (Node *c : cs) {
        int L = label(c->label), N = newblock();
        if (c->begin == c->end) {
          int d = op(O_XOR, x.lo, K((int)c->begin));
          if (w) d = op(O_OR, d, op(O_XOR, x.hi, K((int)(c->begin >> 16))));
          br(simp(d), N, L);
        } else if (!w) {
          int d = op(O_ADD, x.lo, K((int)-c->begin));
          br(op(O_LTU, d, K((int)(c->end - c->begin + 1))), L, N);
        } else {
          Val lo2{K((int)c->begin), K((int)(c->begin >> 16))}, hi2{K((int)c->end), K((int)(c->end >> 16))};
          int m = newblock();
          br(call(u ? "__ltu32" : "__lts32", {x.lo, x.hi, lo2.lo, lo2.hi}, 1)[0], N, m); seal(m); start(m);
          br(call(u ? "__ltu32" : "__lts32", {hi2.lo, hi2.hi, x.lo, x.hi}, 1)[0], N, L);
        }
        seal(N); start(N);
      }
      jmp(D);
    }
    int b = newblock(true); start(b);
    stmt(n->then); jmp(X);
    // the case labels, and X, are complete now
    for (Node *c : cs) seal(label(c->label));
    if (n->default_case) seal(D);
    seal(X); start(X);
  }

  void run() {
    Type *ft = fn->ty;
    int e = newblock(true); start(e);
    scan(fn->body);
    if (isagg(ft->return_ty)) { retbuf = tmpvars++; writevar(cur, retbuf, f.add(cur, O_PARAM, {}, f.nparam++)); }
    for (Obj *p = ft->param_list; p; p = p->param_next) {
      if (isagg(p->ty)) {
        inmem.insert(p);
        int v = tmpvars++; writevar(cur, v, f.add(cur, O_PARAM, {}, f.nparam++)); ptrparam[p] = v; continue;
      }
      int lo = f.add(cur, O_PARAM, {}, f.nparam++), hi = -1;
      if (is32(p->ty)) hi = f.add(cur, O_PARAM, {}, f.nparam++);
      if (inmem.count(p)) { LV l; l.addr = framaddr(p); l.vol = p->ty->is_volatile; stw(l, 0, lo); if (hi >= 0) stw(l, 1, hi); }
      else { writevar(cur, vid(p, 0), lo); if (hi >= 0) writevar(cur, vid(p, 1), hi); }
    }
    if (ft->is_variadic) { vaptr = tmpvars++; writevar(cur, vaptr, f.add(cur, O_PARAM, {}, f.nparam++)); }
    f.nret = isagg(ft->return_ty) || ft->return_ty->kind == TY_VOID ? 0 : is32(ft->return_ty) ? 2 : 1;
    stmt(fn->body);
    ret({});
    for (size_t i = 0; i < f.b.size(); i++) seal((int)i);
  }
};
} // namespace

static bool asm_only(Obj *fn, string &out) {
  Node *b = fn->body ? fn->body->body : nullptr;
  if (!b || b->next || b->kind != ND_ASM) return false;
  if (!b->asm_str) err(b->tok, "only asm(\"...\") with one string is supported");
  out = b->asm_str; return true;
}

static int words(Type *t) { return t->kind == TY_VOID || Gen::isagg(t) ? 0 : Gen::is32(t) ? 2 : 1; }

static Sym *symof(Obj *o) { Func dummy; Gen g(dummy, o); return g.globalsym(o); }

static void emit_gvar(Obj *o) {
  Sym *s = symof(o);
  if (!o->is_definition) return;
  if (o->is_tls) error((char *)"%s: thread-local variables are not supported", o->name);
  if (o->ty->size < 0) error((char *)"%s: variable has an incomplete type", o->name);
  if (s->defined && !o->is_tentative && !s->init.empty()) error((char *)"%s is defined in more than one file", o->name);
  if (s->defined && o->is_tentative) { s->size = std::max(s->size, o->ty->size); return; }
  s->defined = true; s->size = std::max(1, o->ty->size);
  if (!o->init_data) return;
  s->init.resize(s->size);
  uint16_t *w = (uint16_t *)o->init_data;
  for (int i = 0; i < s->size; i++) s->init[i].val = w[i];
  for (Relocation *r = o->rel; r; r = r->next) {
    s->init[r->offset].sym = nullptr; s->init[r->offset].val = (uint16_t)r->addend;
    // resolved by name below
    extern vector<std::tuple<Sym *, int, string, Obj *>> g_relocs;
    g_relocs.emplace_back(s, r->offset, *r->label, nullptr);
  }
}
vector<std::tuple<Sym *, int, string, Obj *>> g_relocs;

void gen_unit(Obj *prog, bool lib) {
  g_relocs.clear();
  map<string, Obj *> names;
  for (Obj *o = prog; o; o = o->next) { names[o->name] = o; for (Obj *s = o->static_lvars; s; s = s->next) names[s->name] = s; }
  for (Obj *o = prog; o; o = o->next) {
    if (o->ty->kind != TY_FUNC) { emit_gvar(o); continue; }
    Sym *s = symof(o); s->is_func = true;
    for (Obj *l = o->static_lvars; l; l = l->next) emit_gvar(l);
    if (!o->is_definition) continue;
    if (s->defined) { if (lib) continue; if (!s->lib) error((char *)"%s is defined in more than one file", o->name); }
    M.funcs.emplace_back(new Func);
    Func &f = *M.funcs.back();
    f.name = o->name; f.sym = s; s->fn = &f; s->defined = true; s->lib = lib;
    f.is_static = o->is_static; f.is_inline = o->is_inline; f.noinl = o->is_noinline; f.lib = lib;
    if (asm_only(o, f.asm_body)) {
      f.is_asm = true;
      f.nret = words(o->ty->return_ty);
      for (Obj *p = o->ty->param_list; p; p = p->param_next) f.nparam += Gen::isagg(p->ty) ? 1 : words(p->ty);
      if (Gen::isagg(o->ty->return_ty)) f.nparam++;
      if (o->ty->is_variadic) f.nparam++;
      continue;
    }
    Gen g(f, o); g.run();
  }
  for (auto &r : g_relocs) {
    auto it = names.find(std::get<2>(r));
    if (it == names.end()) error((char *)"internal: relocation to %s", std::get<2>(r).c_str());
    std::get<0>(r)->init[std::get<1>(r)].sym = symof(it->second);
    if (it->second->ty->kind == TY_FUNC) symof(it->second)->io = 1;   // address taken
  }
}
