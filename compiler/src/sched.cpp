#include "sched.hpp"
#include <cmath>

int litwords(int v) { v &= 0xffff; return (v <= 0x3fff || v >= 0xc000) ? 1 : (v >= 0x6000 && v <= 0x7fff) ? 2 : 3; }

namespace {
const int MD = 30, MR = 22;
struct St {
  u8 D[MD], R[MR];
  u8 nd, nr, pend, C, fl;         // fl: 1 = R unreadable next (after store or an ignored lda), 2 = last can take .ret
  u8 Ab; int16_t Ao;
  u64 done[2];
  float h; float hb;
  int cost;
  float sharing_penalty;
};
struct Rec { St s; int parent; MI mi; };

static float PR[8] = {0, 0, 0.12f, 6, 2.6f, 0.6f, 1.0f, 1.4f};
static bool prinit = [] { const char *e = getenv("MISER16PR"); if (e) sscanf(e, "%f,%f,%f,%f,%f,%f,%f,%f", PR, PR + 1, PR + 2, PR + 3, PR + 4, PR + 5, PR + 6, PR + 7); return true; }();
struct Solver {
  const Problem &p; int W; int K;
  int NV, NN;
  vector<Rec> pool;
  u64 users[256][2]; u8 exitn[256]; struct Dup { int n, v, k; }; vector<Dup> dups;
  float nw[128];
  vector<vector<int>> bucket;
  bool level = false; vector<vector<pair<float, int>>> lev;     // second strategy: compare states with equally many operations done
  std::unordered_set<u64> seen;
  bool hasvirt = false; int virtb = -1;
  int zero = -1;
  vector<int> stamp;
  vector<Solution> sols; int best = 1 << 30;
  vector<pair<int, double>> goals; // index, cost

  Solver(const Problem &p, int w, int k, bool lv = false) : p(p), W(w), K(k), level(lv) {}
  bool dn(const St &s, int n) const { return s.done[n >> 6] >> (n & 63) & 1; }
  bool ready(const St &s, int n) const { return (p.n[n].pred[0] & ~s.done[0]) == 0 && (p.n[n].pred[1] & ~s.done[1]) == 0; }
  bool inA(const St &s, int v) const { return v == p.gA && !hasvirt && s.Ab == p.v[v].base && s.Ao == p.v[v].off; }
  int uses(const St &s, int v) const {
    return __builtin_popcountll(users[v][0] & ~s.done[0]) + __builtin_popcountll(users[v][1] & ~s.done[1]) + exitn[v] - inA(s, v) + (dups.empty() ? 0 : dupuse(s, v));
  }
  int dupuse(const St &s, int v) const { int c = 0; for (auto &d : dups) if (d.v == v && !dn(s, d.n)) c += d.k; return c; }
  bool needed(const St &s, int v) const { return exitn[v] > (int)inA(s, v) || (users[v][0] & ~s.done[0]) || (users[v][1] & ~s.done[1]); }
  bool reload(const St &s, int v) const {
    const SVal &x = p.v[v];
    return x.homeaddr >= 0 && (x.homestore < 0 || dn(s, x.homestore)) && (x.homekill < 0 || !dn(s, x.homekill));
  }
  static int copies(const St &s, int v) { int c = 0; for (int i = 0; i < s.nd; i++) c += s.D[i] == v; for (int i = 0; i < s.nr; i++) c += s.R[i] == v; return c; }
  bool lost(const St &s, int v) const {
    if (v == NOV || p.v[v].konst || !needed(s, v)) return false;
    if (copies(s, v)) return false;
    return !reload(s, v);
  }

  u64 hash(const St &s) const {
    u64 h = 1469598103934665603ull;
    auto mix = [&](u64 x) { h ^= x; h *= 1099511628211ull; h ^= h >> 29; };
    u64 w = 0; int k = 0;
    auto by = [&](u8 b) { w = w << 8 | b; if (++k == 8) { mix(w); w = 0; k = 0; } };
    by(s.nd); for (int i = 0; i < s.nd; i++) by(s.D[i]);
    by(s.nr); for (int i = 0; i < s.nr; i++) by(s.R[i]);
    by(s.pend); by(s.C); by(s.fl); by(s.Ab); by((u8)s.Ao); by((u8)(s.Ao >> 8)); mix(w + k);
    mix(s.done[0]); mix(s.done[1]);
    return h;
  }

  // distance of a value from the place where an operation can use it
  float dist(const St &s, int v) const {
    if (p.v[v].konst) { if (s.nd && s.D[s.nd - 1] == v) return 0; return 0; }
    for (int d = 0; d < s.nd; d++) if (s.D[s.nd - 1 - d] == v) {
      float a = d; if (d >= 2) a = d * 1.1f;
      for (int r = 0; r < s.nr; r++) if (s.R[s.nr - 1 - r] == v) a = std::min(a, 1.0f + 1.5f * r);
      return a;
    }
    for (int r = 0; r < s.nr; r++) if (s.R[s.nr - 1 - r] == v) return 1.0f + 1.5f * r;
    return p.v[v].virt ? 0 : 0.2f;
  }
  vector<int> a2v;                    // home address -> value
  // the value that a load in progress, or a home address on top, stands for
  int coming(const St &s) const { if (s.pend != NOV) return s.pend; if (!s.nd) return -1; int v = a2v[s.D[s.nd - 1]]; return v >= 0 && reload(s, v) && !copies(s, v) && needed(s, v) ? v : -1; }
  float arrange(const St &s0, const SNode &n) const {
    int cv = s0.nd ? coming(s0) : -1; if (cv < 0) return arrange2(s0, n);
    St s = s0; s.D[s.nd - 1] = cv; s.pend = NOV; float a = arrange2(s, n);
    if (s0.pend != NOV) { s = s0; s.D[s.nd++] = cv; s.pend = NOV; a = std::min(a, arrange2(s, n)); } return a;
  }
  // One rounding difference can change which states survive a beam search.
  // Use explicit single-rounding operations for the heuristic on all hosts,
  // including hosts where the compiler emits separate multiply and add.
  float arrange2(const St &s, const SNode &n) const {
    int t = s.nd ? s.D[s.nd - 1] : NOV, m = s.nd > 1 ? s.D[s.nd - 2] : NOV;
    switch (n.op) {
    case O_CALL: case O_ICALL: case O_NOP: {
      int na = (int)n.a.size(); if (!na) return 0;
      // longest prefix of the arguments already on top
      int best = 0;
      for (int k = std::min(na, (int)s.nd); k > 0; k--) {
        bool ok = true; for (int i = 0; i < k && ok; i++) ok = s.D[s.nd - k + i] == n.a[i];
        if (ok) { best = k; break; }
      }
      float c = 0; for (int i = best; i < na; i++) if (!p.v[n.a[i]].konst) c += std::fma(0.4f, std::min(3.f, dist(s, n.a[i])), 0.6f);
      return c;
    }
    case O_LOAD: return p.v[n.a[0]].konst ? 0 : dist(s, n.a[0]);
    case O_STORE: case O_ADD: case O_SUB: case O_ADDC: case O_SUBC: case O_AND: case O_OR: case O_XOR: case O_LTS: case O_LTU: case O_MULLO: case O_MULHI: {
      int a = n.a[0], b = n.a[1]; if (n.op == O_STORE) std::swap(a, b);     // want a in NOS, b in T
      if (m == a && t == b) return 0;
      if (n.comm && m == b && t == a) return 0;
      if (a == b) return (t == a ? 1 : dist(s, a) + 1);
      bool ka = p.v[a].konst, kb = p.v[b].konst;
      if (kb && !ka) return dist(s, a);
      if (ka && !kb) return dist(s, b) + (n.comm ? 0 : 1);
      if (ka && kb) return 0;
      if (m == b && t == a) return 1;
      float da = dist(s, a), db = dist(s, b);
      return da + db + (n.comm ? 0 : 0.3f);
    }
    default: return dist(s, n.a[0]);
    }
  }
  float heur(const St &s) const {
    float h = s.hb + s.sharing_penalty; if (s.pend != NOV) h += 0.8f;
    // junk, and constants already in place
    for (int i = 0; i < s.nd; i++) {
      int v = s.D[i];
      if (i == s.nd - 1 && s.pend == NOV && a2v[v] >= 0 && coming(s) >= 0) { h -= 0.9f; continue; }
      int u = uses(s, v);
      if (!u) h += 0.7f;
      else if (p.v[v].konst) h = std::fma(-0.9f, float(p.v[v].words), h);
    }
    for (int i = 0; i < s.nr; i++) { int u = uses(s, s.R[i]); if (!u) h += 0.5f; else h += 0.25f; }
    // values that only exist in memory
    // values that only exist in memory, one reload per use; further uses of the others need a copy
    for (int v : multi) {
      int u = uses(s, v); if (!u) continue; int c = copies(s, v) + (s.pend == v); if (!c && !avail(s, v)) c = 1;
      if (u > c) h = std::fma(float(u - c), p.v[v].homeaddr >= 0 ? PR[4] : PR[5], h);
      if (c > 1 && p.v[v].homeaddr >= 0) h = std::fma(float(std::min(c, u) - 1), PR[7], h);
    }
    // the operation that is easiest to do next, plus a hint of all the others
    float bestn = 1e9f; bool any = false; float sum = 0;
    for (int w = 0; w < 2; w++) for (u64 m = all[w] & ~s.done[w]; m; m &= m - 1) {
      int i = w * 64 + __builtin_ctzll(m); any = true;
      if (!ready(s, i)) continue;
      bool ok = true;
      for (int a : p.n[i].a) if (!avail(s, a)) { ok = false; break; }
      if (!ok) continue;
      float c = arrange(s, p.n[i]); if (c < bestn) bestn = c; sum += std::min(c, 3.f);
    }
    if (any) {
      if (bestn < 1e8f) h += std::fma(PR[2], sum - bestn, bestn);
      if (p.gk == G_EXACT) h = std::fma(0.2f, exitdist(s), h);
    } else h += exitdist(s);
    return h;
  }
  u64 all[2]; vector<int> homed, multi; vector<int> defnode;
  bool avail(const St &s, int v) const { return defnode[v] < 0 || dn(s, defnode[v]); }
  float exitdist(const St &s) const {
    if (p.gk == G_FREE) return 0;
    if (p.gk == G_CLEAN) {
      float c = 0;
      if (!p.mustR.empty() || forceR) { int k = 0; while (k < s.nr && k < (int)p.mustR.size() && s.R[k] == p.mustR[k]) k++; c += 1.5f * (p.mustR.size() - k) + 0.7f * (s.nr - k); }
      for (int v : p.need) if (!copies(s, v)) c += p.v[v].konst ? p.v[v].words : 1;
      return c;
    }
    int nD = (int)tD.size(); int k = 0;
    while (k < s.nd && k < nD && s.D[k] == tD[k]) k++;
    float c = 0;
    c += 0.8f * (s.nd - k);
    for (int i = k; i < nD; i++) c += p.v[tD[i]].konst ? p.v[tD[i]].words : 1.0f;
    int r = 0; while (r < s.nr && r < (int)p.gR.size() && s.R[r] == p.gR[r]) r++;
    c += std::fma(0.8f, float(s.nr - r), 1.2f * (p.gR.size() - r));
    // Order: what lies above the finished part has to travel over R, which keeps the order of D items
    // (lowest on top) and pops R items top first. Count the pairs that would come out wrong.
    int seq[MD + MR], q = 0;
    for (int i = k; i < s.nd; i++) seq[q++] = s.D[i];
    for (int i = s.nr; i-- > r;) seq[q++] = s.R[i];
    int pos[MD + MR]; for (int i = 0; i < q; i++) { pos[i] = -1; for (int j = k; j < nD; j++) if (tD[j] == seq[i]) { pos[i] = j; break; } }
    int inv = 0; for (int i = 0; i < q; i++) if (pos[i] >= 0) for (int j = i + 1; j < q; j++) if (pos[j] >= 0 && pos[i] > pos[j]) inv++;
    return std::fma(0.6f, float(inv), c);
  }
  vector<int> tD; bool forceR = false;

  // Check, score and queue a child state.
  void push(St &c, int parent, MI mi, int words) {
    c.cost += words;
    if (c.cost >= best) return;
    if (c.nd > capd || c.nr > capr) return;
    if (hasvirt && !virtok(c)) return;
    u64 h = hash(c);
    if (!seen.insert(h).second) return;
    // A shared subroutine needs the top of the return stack for its
    // caller. Favor sequences that leave it free in compact builds.
    if (O.maxsw && O.outline && mi.k == MI_ALU) {
      const St &prev = pool[parent].s;
      // A fused A load replaces its parent ALU candidate. Score once.
      c.sharing_penalty = prev.sharing_penalty;
      bool reads_return = (mi.enc & 0x1f00) == 0x0200 && prev.pend == NOV;
      if (c.nr != prev.nr || reads_return) c.sharing_penalty += 0.5f;
      // Prefer canonical load, readback and store forms. These occur
      // in many functions, so the linker can often share them.
      if ((mi.enc & 0x18) == 0x08 && mi.enc != 0x4008) c.sharing_penalty += 0.5f;
      if ((mi.enc & 0x18) == 0x10 && mi.enc != 0x4170) c.sharing_penalty += 0.5f;
      if (prev.pend != NOV && mi.enc != 0x4200) c.sharing_penalty += 0.5f;
    }
    c.h = heur(c);
    if (level) {
      pool.push_back({c, parent, mi});
      auto &q = lev[__builtin_popcountll(c.done[0]) + __builtin_popcountll(c.done[1])];
      q.push_back({c.cost + PR[6] * c.h, (int)pool.size() - 1}); std::push_heap(q.begin(), q.end(), std::greater<>());
      return;
    }
    if ((int)bucket.size() <= c.cost + 4) bucket.resize(c.cost + 40);
    pool.push_back({c, parent, mi});
    bucket[c.cost].push_back((int)pool.size() - 1);
  }
  bool virtok(const St &c) const {
    if (c.Ab != virtb) return false;
    for (size_t i = 0; i < p.n.size(); i++) if (!dn(c, (int)i) && p.n[i].op == O_LOAD && p.v[p.n[i].a[0]].virt && p.v[p.n[i].a[0]].off < c.Ao) return false;
    if (p.gA >= 0 && p.v[p.gA].off < c.Ao) return false;
    return true;
  }
  void mark(St &c, int n) { c.done[n >> 6] |= 1ull << (n & 63); c.hb -= nw[n]; }

  // stack effect of one ALU word: T' = v (srcT / srcN say that v is the old T / N)
  bool stk(St &c, int v, int dd, bool srcT, bool srcN, bool P, bool N) const {
    int nd = c.nd;
    if (N) { if (nd < 2) return false; }
    u8 n = nd > 1 ? c.D[nd - 2] : NOV;
    switch (dd) {
    case 0: if (nd < 1 && !srcT) return false; if (!srcT) c.D[nd - 1] = v; break;
    case 1: if (nd < 1 && srcT) return false; if (nd < 2 && srcN) return false; c.D[c.nd++] = v; break;
    case 2: if (nd < 2) return false; c.D[nd - 2] = c.D[nd - 1]; c.D[nd - 1] = v; break;
    case 3: if (nd < 1) return false; if (nd == 1 && !srcN) return false;
      c.nd--; if (!srcN) c.D[c.nd - 1] = v; break;
    }
    if (dd == 0 && srcN && nd < 2) return false;
    if (P) { if (!c.nr) return false; c.nr--; }
    if (N) c.R[c.nr++] = n;
    return true;
  }

  // One ALU word whose new T is v. extra: bits or'ed into the encoding (S L a). Tries the useful
  // combinations of data stack field, return stack pop and push.
  void alu(int idx, const St &s0, int ss, int lll, int v, bool srcT, bool srcN, bool srcR, int compute, int kind, int node = -1, int force_dd = -1) {
    // kind: 0 plain, 1 store, 2 a!, 3 ld (T kept), 4 multiply issue low, 5 high
    const St &s = pool_s(idx, s0);
    u8 t = s.nd ? s.D[s.nd - 1] : NOV, n = s.nd > 1 ? s.D[s.nd - 2] : NOV, r = s.nr ? s.R[s.nr - 1] : NOV;
    bool rjunk = false;
    for (int dd = 0; dd < 4; dd++) {
      if (force_dd >= 0 && dd != force_dd) continue;
      for (int pn = 0; pn < 3; pn++) {
        bool P = pn == 1, N = pn == 2;
        if (P && (!s.nr || kind >= 4)) continue;
        if (N && (kind == 1 || kind == 3)) continue;
        if (kind == 2 && P) continue;
        if (kind == 0 && !compute && dd == 0 && srcT && !P && !N) continue;
        St c = s;
        if (compute >= 0 && node >= 0) mark(c, node);
        if (!stk(c, v, dd, srcT, srcN, P, N)) continue;
        c.pend = NOV; c.fl = 0;
        (void)rjunk;
        if (kind == 1) c.fl = 1;
        if (kind == 0 || kind == 2) { if (!P && !N && !(s.fl & 1) && s.pend == NOV) c.fl = 2; }
        if (kind == 2) { c.Ab = p.v[t].base; c.Ao = p.v[t].off; }
        if (kind >= 3) c.pend = p.n[node].res;
        if (ss == 1) c.C = node >= 0 ? (u8)node : NOV;
        // useless copies
        if (!check(s, c, t, n, r, v, srcT || srcN || srcR || !compute)) continue;
        u16 e = aluenc(ss, lll, dd, kind == 1 || kind == 2 || kind >= 4, kind >= 2, P || kind == 5, N, kind >= 4);
        push(c, idx, MI{MI_ALU, e}, 1);
        // the same word can start a load through A
        if ((kind == 0) && !N && O.has_a && s.Ab != NOV) fuse(idx, c, e);
      }
    }
  }
  const St &pool_s(int, const St &s) const { return s; }
  void fuse(int idx, const St &c0, u16 e) {
    for (int w = 0; w < 2; w++) for (u64 m = loads[w] & ~c0.done[w]; m; m &= m - 1) {
      int i = w * 64 + __builtin_ctzll(m); const SNode &n = p.n[i]; const SVal &a = p.v[n.a[0]];
      if (!n.ramload || a.base != c0.Ab || a.off != c0.Ao || !ready(c0, i)) continue;
      St c = c0; mark(c, i); c.Ao++; c.pend = n.res; c.fl = 0; c.cost = c0.cost - 1;
      // the address may have been needed only by this load
      push(c, idx, MI{MI_ALU, (u16)(e | 0x9)}, 1);
      return;
    }
  }
  u64 loads[2];

  bool check(const St &s, const St &c, u8 t, u8 n, u8 r, int v, bool dup) const {
    if (lost(c, t) || (n != NOV && lost(c, n)) || (r != NOV && c.nr < s.nr && lost(c, r))) return false;
    if (s.pend != NOV && s.pend != v && lost(c, s.pend)) return false;
    // more copies than uses are pointless
    if (dup && v != NOV) { int cc = copies(c, v); if (cc > 1 && cc > copies(s, v) && cc > uses(c, v)) return false; }
    if (n != NOV && c.nr > s.nr) { int cc = copies(c, n); if (!needed(c, n) || (cc > 1 && cc > uses(c, n) && cc > copies(s, n))) return false; }
    return true;
  }
  bool carrybusy(const St &s) const {       // a carry that is still to be used
    return s.C != NOV && carryuser[s.C] >= 0 && !dn(s, carryuser[s.C]);
  }
  vector<int> carryuser;

  void lit(int idx, const St &s, int v) {
    const SVal &x = p.v[v];
    if (x.words == 3 && carrybusy(s)) return;
    if (copies(s, v) >= uses(s, v)) return;
    St c = s; c.D[c.nd++] = v; c.fl = 0; if (x.words == 3) c.C = NOV;
    MI m{MI_LIT}; m.val = x.cval; m.sym = x.sym;
    push(c, idx, m, x.words);
  }

  void expand(int idx) {
    St s = pool[idx].s;
    u8 t = s.nd ? s.D[s.nd - 1] : NOV, n = s.nd > 1 ? s.D[s.nd - 2] : NOV, r = s.nr ? s.R[s.nr - 1] : NOV;
    if (s.pend != NOV) {                                      // the loaded word must be taken now
      if (!needed(s, s.pend)) { St c = s; c.pend = NOV; c.fl = 1; c.cost = s.cost; // result unused (volatile read)
        u64 h = hash(c); if (seen.insert(h).second) { c.h = heur(c); pool.push_back({c, pool[idx].parent, pool[idx].mi}); expand((int)pool.size() - 1); } return; }
      alu(idx, s, 0, 2, s.pend, false, false, true, 0, 0);
      return;
    }
    // finished?
    goal(idx);
    bool Rok = !(s.fl & 1);
    bool cb = carrybusy(s);
    bool lits[256] = {};
    auto want = [&](int v) { if (!lits[v]) { lits[v] = true; lit(idx, s, v); } };
    int loadpush = 0;
    for (int w = 0; w < 2; w++) for (u64 m = all[w] & ~s.done[w]; m; m &= m - 1) {
      int i = w * 64 + __builtin_ctzll(m); const SNode &nd = p.n[i];
      if (!ready(s, i)) continue;
      bool av = true; for (int a : nd.a) if (!avail(s, a)) { av = false; break; }
      switch (nd.op) {
      case O_CALL: case O_ICALL: {
        if (!av) break;
        int na = (int)nd.a.size();
        if (hasvirt || cb) break;
        for (int sw = 0; sw < (nd.comm ? 2 : 1); sw++) {
          auto arg = [&](int k) { return nd.a[sw ? (k ^ 1) : k]; };
          bool ok = s.nd >= na; for (int k = 0; k < na && ok; k++) ok = s.D[s.nd - na + k] == arg(k);
          if (ok) {
            St c = s; mark(c, i); c.nd -= na; c.C = NOV; c.Ab = NOV; c.Ao = 0; c.fl = 0;
            bool bad = false; for (int a : nd.a) if (lost(c, a)) bad = true;
            if (!bad) {
              if (nd.nres > 0) c.D[c.nd++] = nd.res >= 0 ? nd.res : dummyv;
              if (nd.nres > 1) c.D[c.nd++] = nd.res2 >= 0 ? nd.res2 : dummyv;
              MI mi{MI_CALL}; mi.sym = nd.sym; mi.enc = (u16)(na << 8 | nd.nres); push(c, idx, mi, 1);
            }
          }
          // push the next argument
          for (int k = std::min(na - 1, (int)s.nd); k >= 0; k--) {
            bool pre = true; for (int q = 0; q < k && pre; q++) pre = s.D[s.nd - k + q] == arg(q);
            if (!pre) continue;
            operand(idx, s, arg(k), want);
            break;
          }
        }
        break;
      }
      case O_LOAD: {
        if (!av) break;
        int a = nd.a[0]; const SVal &x = p.v[a];
        if (nd.ramload && O.has_a && s.Ab != NOV && x.base == s.Ab && x.off == s.Ao) {      // lda on its own
          St c = s; mark(c, i); c.Ao++; c.pend = nd.res; c.fl = 0;
          push(c, idx, MI{MI_ALU, aluenc(0, 0, 0, 0, 1, 0, 0, 1)}, 1);
          if (s.nr && !needed(s, r)) { St d = s; mark(d, i); d.Ao++; d.pend = nd.res; d.fl = 0; d.nr--; push(d, idx, MI{MI_ALU, aluenc(0, 0, 0, 0, 1, 1, 0, 1)}, 1); }
        }
        if (x.virt) break;
        if (t == a) {
          alu(idx, s, 0, 0, t, true, false, false, 1, 3, i, 0);
          if (n != NOV) alu(idx, s, 0, 0, t, true, false, false, 1, 3, i, 3);
          if (nd.ramload && O.has_a && !hasvirt && seqload[i]) {
            alu(idx, s, 0, 1, n, false, true, false, 0, 2, -1, 3);
            if (uses(s, a) > 1) alu(idx, s, 0, 0, t, true, false, false, 0, 2, -1, 0);
          }
        } else if (x.konst && loadpush < 6) { loadpush++; want(a); }
        else if (!x.konst) operand(idx, s, a, want);
        break;
      }
      case O_STORE: {
        if (!av) break;
        int a = nd.a[0], v = nd.a[1];
        if (t == a && n == v) {
          int k = kills[i]; bool bad = false;
          if (k >= 0) { St c = s; mark(c, i); if (lost(c, k)) bad = true; }
          if (!bad) {
            alu(idx, s, 0, 1, n, false, true, false, 1, 1, i, 3);
            alu(idx, s, 0, 0, t, true, false, false, 1, 1, i, 3);
            if (uses(s, a) > 1 && uses(s, v) > 1) alu(idx, s, 0, 0, t, true, false, false, 1, 1, i, 0);
            if (zero >= 0 && uses(s, zero) > copies(s, zero)) { alu(idx, s, 0, 7, zero, false, false, false, 1, 1, i, 3); alu(idx, s, 0, 7, zero, false, false, false, 1, 1, i, 0); }
          }
        } else {
          if (p.v[a].konst) { if (t == v) want(a); else operand(idx, s, v, want); }
          else if (t == v) operand(idx, s, a, want);
          else { operand(idx, s, v, want); if (t != a) operand(idx, s, a, want); }
        }
        break;
      }
      case O_ADD: case O_SUB: case O_ADDC: case O_SUBC: case O_AND: case O_OR: case O_XOR: case O_LTS: case O_LTU: case O_MULLO: case O_MULHI: {
        if (nd.carry >= 0 && s.C != nd.carry) break;
        if ((nd.op == O_ADD || nd.op == O_SUB) && cb) break;
        // Three-word literals end in an addition, which overwrites carry.
        // Put the high half's constants on a stack before the low half runs.
        if (carryuser[i] >= 0) {
          bool waiting = false;
          for (int arg : p.n[carryuser[i]].a) {
            if (p.v[arg].words != 3 || copies(s, arg)) continue;
            want(arg);
            waiting = true;
          }
          if (waiting) break;
        }
        int a = nd.a[0], b = nd.a[1];
        if (av && s.nd >= 2 && ((n == a && t == b) || (nd.comm && n == b && t == a))) {
          static const int code[][3] = {{O_ADD, 1, 0}, {O_SUB, 1, 1}, {O_ADDC, 1, 2}, {O_SUBC, 1, 3}, {O_AND, 0, 3}, {O_OR, 0, 4}, {O_XOR, 0, 5}, {O_LTS, 3, 1}, {O_LTU, 3, 3}};
          if (nd.op == O_MULLO || nd.op == O_MULHI) {
            int k = nd.op == O_MULLO ? 4 : 5;
            alu(idx, s, 0, 0, t, true, false, false, 1, k, i, 0);
          } else for (auto &cd : code) if (cd[0] == nd.op) alu(idx, s, cd[1], cd[2], nd.res, false, false, false, 1, 0, i);
        } else {
          bool ka = p.v[a].konst, kb = p.v[b].konst;
          if (kb && t == a) want(b);
          else if (ka && t == b) want(a);
          else if (ka && !nd.comm && !kb) { want(a); if (avail(s, b)) operand(idx, s, b, want); }
          else if (av) { if (ka && kb) want(a); if (!ka && t != a) operand(idx, s, a, want); if (!kb && t != b) operand(idx, s, b, want); }
          else { if (!ka && avail(s, a) && t != a) operand(idx, s, a, want); if (!kb && avail(s, b) && t != b) operand(idx, s, b, want); }
        }
        break;
      }
      default: {                                               // one operand, in T
        int a = nd.a[0]; if (!av) break;
        static const int code[][3] = {{O_NOT, 0, 6}, {O_SHR1, 2, 0}, {O_SAR1, 2, 1}, {O_EQZ, 3, 5}, {O_NEZ, 3, 7}};
        if (t == a) { for (auto &cd : code) if (cd[0] == nd.op) alu(idx, s, cd[1], cd[2], nd.res, false, false, false, 1, 0, i); }
        else operand(idx, s, a, want);
      }
      }
    }
    // a step of A without using the word (pointer moves past an element)
    if (hasvirt) {
      int mn = p.gA >= 0 ? p.v[p.gA].off : 1 << 20;
      for (size_t i = 0; i < p.n.size(); i++) if (!dn(s, (int)i) && p.n[i].op == O_LOAD && p.v[p.n[i].a[0]].virt) mn = std::min(mn, p.v[p.n[i].a[0]].off);
      if (mn > s.Ao && mn < 1 << 20) { St c = s; c.Ao++; c.fl = 1; push(c, idx, MI{MI_ALU, aluenc(0, 0, 0, 0, 1, 0, 0, 1)}, 1); }
    } else if (p.gA >= 0 && !(s.Ab == p.v[p.gA].base && s.Ao == p.v[p.gA].off)) {
      if (t == p.gA) alu(idx, s, 0, 1, n, false, true, false, 0, 2, -1, 3);
      else operand(idx, s, p.gA, want);
    }
    // exit layout constants and copies
    if (p.gk >= G_EXACT) {
      bool fin = (s.done[0] & all[0]) == all[0] && (s.done[1] & all[1]) == all[1];
      int k = 0; while (k < s.nd && k < (int)tD.size() && s.D[k] == tD[k]) k++;
      if (k == s.nd && k < (int)tD.size()) operand(idx, s, tD[k], want);
      for (int v : tD) if (!copies(s, v) && avail(s, v) && (fin || !p.v[v].konst)) operand(idx, s, v, want);
      for (int v : p.gR) if (!copies(s, v) && avail(s, v) && (fin || !p.v[v].konst)) operand(idx, s, v, want);
      if (s.nr < (int)p.gR.size()) { bool pre = true; for (int i = 0; i < s.nr; i++) pre &= s.R[i] == p.gR[i]; if (pre) { int v = p.gR[s.nr]; if (t != v && n != v) operand(idx, s, v, want); else if (t == v) for (int x : tD) if (p.v[x].konst) want(x); } }
    } else if (p.gk == G_CLEAN) {
      for (int v : p.need) if (p.v[v].konst || !copies(s, v)) operand(idx, s, v, want);
    } else for (int v : p.need) if (!copies(s, v)) operand(idx, s, v, want);
    if (p.cond >= 0 && p.v[p.cond].konst) want(p.cond);
    if (p.cond >= 0 && t != p.cond && avail(s, p.cond)) operand(idx, s, p.cond, want);

    // reload from a memory home
    for (int v : homed) if (p.v[v].homeaddr == t && needed(s, v) && !copies(s, v) && reload(s, v)) { St c = s; c.pend = v; c.fl = 0; push(c, idx, MI{MI_ALU, aluenc(0, 0, 0, 0, 1)}, 1); }
    // pure stack moves
    if (n != NOV) alu(idx, s, 0, 1, n, false, true, false, 0, 0);
    else if (t != NOV) alu(idx, s, 0, 1, NOV, false, true, false, 0, 0, -1, 3);
    if (t != NOV) alu(idx, s, 0, 0, t, true, false, false, 0, 0);
    else if (s.nr && !needed(s, r)) alu(idx, s, 0, 0, NOV, true, false, false, 0, 0, -1, 0);
    if (Rok && r != NOV && needed(s, r)) alu(idx, s, 0, 2, r, false, false, true, 0, 0);
    if (zero >= 0 && t != NOV && !needed(s, t) && uses(s, zero) > copies(s, zero)) alu(idx, s, 0, 7, zero, false, false, false, 0, 0);
  }
  // make v appear on top, if it is a constant or only in memory
  template <class Fn> void operand(int, const St &s, int v, Fn want) {
    const SVal &x = p.v[v];
    if (x.virt) return;
    if (x.konst) { want(v); return; }
    if (copies(s, v)) return;
    if (reload(s, v)) {
      int t = s.nd ? s.D[s.nd - 1] : NOV;
      if (t != x.homeaddr) {
        St c = s; c.D[c.nd++] = x.homeaddr; c.fl = 0; const SVal &a = p.v[x.homeaddr];
        MI m{MI_LIT}; m.val = a.cval; m.sym = a.sym; push(c, curidx, m, a.words);
      }
    }
  }
  int capd, capr;
  int curidx = 0; vector<char> homepush; int dummyv = NOV;
  vector<char> seqload; vector<int> kills;

  void goal(int idx) {
    const St &s = pool[idx].s;
    if ((s.done[0] & all[0]) != all[0] || (s.done[1] & all[1]) != all[1]) return;
    if (p.gA >= 0 && !(s.Ab == p.v[p.gA].base && s.Ao == p.v[p.gA].off)) return;
    int nd = s.nd;
    double cost = s.cost + s.sharing_penalty;
    if (p.cond >= 0) { if (!nd || s.D[nd - 1] != p.cond) return; nd--; }
    if (p.jna && (s.fl & 1)) cost += 1;           // a nop has to separate the load from jna
    if (p.gk == G_EXACT || p.gk == G_RET || p.gk == G_TAIL) {
      if (nd != (int)p.gD.size() || s.nr != (int)p.gR.size()) return;
      for (int i = 0; i < nd; i++) if (s.D[i] != p.gD[i]) return;
      for (int i = 0; i < s.nr; i++) if (s.R[i] != p.gR[i]) return;
      if (p.gk == G_RET && !(s.fl & 2)) cost += (s.fl & 1) ? 2 : 1;
    } else {
      int cnt[256] = {};
      for (int i = 0; i < nd; i++) cnt[s.D[i]]++;
      for (int i = 0; i < s.nr; i++) cnt[s.R[i]]++;
      if (p.gk == G_CLEAN) {
        if (nd + s.nr != (int)p.need.size()) return;
        cost += 0.2 * s.nr + 2.0 * std::max(0, s.nr - 2);          // a join with much on R is expensive to match
        for (int v : p.need) if (--cnt[v] < 0) return;
        if (!p.mustR.empty() || forceR) { if (s.nr != (int)p.mustR.size()) return; for (int i = 0; i < s.nr; i++) if (s.R[i] != p.mustR[i]) return; }
      } else {
        set<int> nn(p.need.begin(), p.need.end());
        for (int v : nn) if (!cnt[v] && !p.v[v].konst) return;
        int junk = 0; for (int i = 0; i < nd; i++) junk += !nn.count(s.D[i]); for (int i = 0; i < s.nr; i++) junk += !nn.count(s.R[i]);
        cost += 0.75 * junk + 0.15 * s.nr;
      }
    }
    goals.push_back({idx, cost});
    best = std::min(best, (int)(cost + (K > 1 ? 2.99 : 0.99)));
  }

  vector<Solution> run() {
    NV = (int)p.v.size(); NN = (int)p.n.size();
    if (NV > MAXV || NN > MAXN) return {};
    memset(users, 0, sizeof users); memset(exitn, 0, sizeof exitn);
    defnode.assign(256, -1); carryuser.assign(256, -1); seqload.assign(NN, 0); kills.assign(NN, -1); homepush.assign(256, 0);
    loads[0] = loads[1] = all[0] = all[1] = 0;
    bool preload = false;
    for (int i = 0; i < NN; i++) {
      const SNode &n = p.n[i]; all[i >> 6] |= 1ull << (i & 63);
      { map<int, int> cn; for (int a : n.a) { users[a][i >> 6] |= 1ull << (i & 63); cn[a]++; } for (auto &c : cn) if (c.second > 1 && n.op != O_STORE) dups.push_back({i, c.first, c.second - 1}); }
      if (n.res >= 0) defnode[n.res] = i;
      if (n.res2 >= 0) defnode[n.res2] = i;
      if (n.carry >= 0) {
        carryuser[n.carry] = i;
        for (int arg : n.a) if (p.v[arg].words == 3) preload = true;
      }
      if (n.op == O_LOAD && n.ramload) loads[i >> 6] |= 1ull << (i & 63);
      float w = 1;
      if (n.op == O_LOAD) w = p.v[n.a[0]].virt ? 1.5f : 2; else if (n.op == O_MULLO || n.op == O_MULHI) w = 2; else if (n.op == O_STORE) w = 1.6f;
      for (int a : n.a) if (p.v[a].konst) w = std::fma(float(p.v[a].words), 0.9f, w);
      if (n.op == O_CALL || n.op == O_ICALL) { int k = 0; for (int a : n.a) k += !p.v[a].konst; w += PR[0] * k; }
      else for (int a : n.a) if (!p.v[a].konst) w += PR[1];
      nw[i] = w;
    }
    for (int i = 0; i < NN; i++) if (p.n[i].op == O_LOAD && p.n[i].ramload) {
      const SVal &a = p.v[p.n[i].a[0]];
      for (int j = 0; j < NN; j++) if (j != i && p.n[j].op == O_LOAD && p.n[j].ramload && p.v[p.n[j].a[0]].base == a.base && p.v[p.n[j].a[0]].off == a.off + 1) seqload[i] = 1;
    }
    a2v.assign(256, -1);
    for (int v = 0; v < NV; v++) {
      if (p.v[v].homeaddr >= 0) { homed.push_back(v); if (p.v[v].homekill < 0 || a2v[p.v[v].homeaddr] < 0) a2v[p.v[v].homeaddr] = v; }
      if (p.v[v].homekill >= 0) kills[p.v[v].homekill] = v;
      if (p.v[v].konst && !p.v[v].sym && p.v[v].cval == 0) zero = v;
      if (p.v[v].virt) { hasvirt = true; virtb = p.v[v].base; }
    }
    for (int v : p.need) exitn[v]++;
    if (p.gk >= G_EXACT) { for (int v : p.gD) exitn[v]++; for (int v : p.gR) exitn[v]++; }
    if (p.cond >= 0) exitn[p.cond]++;
    if (p.gA >= 0 && !hasvirt) exitn[p.gA]++;
    forceR = !p.mustR.empty();
    tD = p.gD; if (p.gk < G_EXACT) tD.clear(); if (p.cond >= 0) tD.push_back(p.cond);
    St s; memset(&s, 0, sizeof s);
    if (p.D.size() > MD - 4 || p.R.size() > MR - 4) return {};
    capd = std::min(MD - 3, std::max({p.maxd, (int)p.D.size() + 3, (int)p.gD.size() + 3})); capr = std::min(MR - 3, std::max({p.maxr, (int)p.R.size() + 1, (int)p.gR.size() + 1}));
    for (int v : p.D) s.D[s.nd++] = v;
    for (int v : p.R) s.R[s.nr++] = v;
    s.pend = NOV; s.C = NOV; s.Ab = NOV;
    if (p.Aval >= 0) { s.Ab = p.v[p.Aval].base; s.Ao = p.v[p.Aval].off; }
    for (int i = 0; i < NN; i++) s.hb += nw[i];
    if (exitn[NOV]) return {};
    for (int v = 0; v < NV; v++) if (!p.v[v].konst && !p.v[v].virt && (p.v[v].homeaddr >= 0 || uses(s, v) > 1)) multi.push_back(v);
    s.h = heur(s); s.fl = 0;
    int limit = 40 + 8 * NN + 4 * (int)(p.D.size() + p.R.size() + p.need.size() + p.gD.size() + p.gR.size());
    pool.reserve(4096); pool.push_back({s, -1, MI{MI_ALU}});
    bucket.resize(64); bucket[0].push_back(0); seen.insert(hash(s));
    // An early literal needs a place to wait on either stack. Give only
    // those blocks extra search space to explore both placements.
    if (preload) W *= 2;
    if (level) {
      lev.resize(NN + 1); lev[0].push_back({s.h, 0});
      for (int l = 0; l <= NN; l++) {
        int left = l == NN ? W * 60 : W * PR[3];
        while (!lev[l].empty() && (left-- > 0 || (l < NN && lev[l + 1].empty() && left > -W * 60))) {
          std::pop_heap(lev[l].begin(), lev[l].end(), std::greater<>()); int i = lev[l].back().second; lev[l].pop_back();
          if (pool[i].s.cost >= best) continue;
          curidx = i; expand(i);
        }
        vector<pair<float, int>>().swap(lev[l]);
      }
    } else for (size_t c = 0; c < bucket.size() && (int)c < best && (int)c < limit; c++) {
      vector<int> b; b.swap(bucket[c]);
      if (b.empty()) continue;
      auto lt = [&](int x, int y) { float a = pool[x].s.h, d = pool[y].s.h; return a != d ? a < d : x < y; };
      if ((int)b.size() > W) { std::nth_element(b.begin(), b.begin() + W, b.end(), lt); b.resize(W); }
      std::sort(b.begin(), b.end(), lt);
      for (int i : b) { curidx = i; expand(i); }
    }
    std::stable_sort(goals.begin(), goals.end(), [](auto &a, auto &b) { return a.second < b.second; });
    vector<Solution> out; set<vector<int>> lay;
    for (auto &g : goals) {
      if ((int)out.size() >= K) break;
      Solution sol; sol.ok = true; sol.cost = g.second;
      const St &e = pool[g.first].s; int nd = e.nd - (p.cond >= 0);
      sol.D.assign(e.D, e.D + nd); sol.R.assign(e.R, e.R + e.nr);
      vector<int> key = sol.D; key.push_back(-1); key.insert(key.end(), sol.R.begin(), sol.R.end());
      if (!lay.insert(key).second) continue;
      sol.fold = e.fl & 2;
      for (int i = g.first; i > 0 && pool[i].parent >= 0; i = pool[i].parent) {
        sol.code.push_back(pool[i].mi);
        sol.maxd = std::max(sol.maxd, (int)pool[i].s.nd + 1); sol.maxr = std::max(sol.maxr, (int)pool[i].s.nr);
      }
      sol.maxd = std::max(sol.maxd, (int)p.D.size()); sol.maxr = std::max(sol.maxr, (int)p.R.size());
      std::reverse(sol.code.begin(), sol.code.end());
      if (p.jna && (e.fl & 1)) sol.code.push_back(MI{MI_ALU, aluenc(0, 0, 0)});
      if (p.gk == G_RET && !sol.fold) {
        if (e.fl & 1) sol.code.push_back(MI{MI_ALU, aluenc(0, 0, 0)});
        sol.code.push_back(MI{MI_ALU, aluenc(0, 0, 0, 0, 0, 0, 0, 0, 1)});
      } else if (p.gk == G_RET) sol.code.back().enc |= 0x80;
      out.push_back(std::move(sol));
    }
    return out;
  }
};
} // namespace

vector<Solution> solve(const Problem &p, int beam, int kbest, bool hard) {
  vector<Solution> a, b;
  { Solver s(p, beam, kbest, true); a = s.run(); }
  if (hard && a.empty()) { Solver s(p, beam, kbest); b = s.run(); }
  return a.empty() ? b : a;
}

// Code that always exists: every value goes through a word of memory. Used when the search finds nothing.
Solution naive(const Problem &p, Sym *scr) {
  Solution sol; int NV = (int)p.v.size(), NN = (int)p.n.size();
  if (p.gA >= 0 || p.Aval >= 0 || p.jna) { if (getenv("MISER16DBG")) fprintf(stderr, "naive: A\n"); return sol; }
  for (auto &v : p.v) if (v.virt) return sol;
  vector<char> used(NV, 0);
  for (auto &n : p.n) for (int a : n.a) used[a] = 1;
  for (int v : p.need) used[v] = 1; for (int v : p.gD) used[v] = 1; for (int v : p.gR) used[v] = 1; for (int v : p.mustR) used[v] = 1;
  if (p.cond >= 0) used[p.cond] = 1;
  vector<int> slot(NV, -1); int ns = 0; auto &c = sol.code;
  auto alu = [&](u16 e) { MI m{MI_ALU}; m.enc = e; c.push_back(m); };
  auto lit = [&](int v, Sym *s) { MI m{MI_LIT}; m.val = v; m.sym = s; c.push_back(m); };
  auto drop = [&] { alu(aluenc(0, 1, 3)); };
  auto save = [&](int v) { if (used[v] && !p.v[v].konst && slot[v] < 0) { slot[v] = ns++; lit(slot[v], scr); alu(aluenc(0, 1, 3, 1)); } drop(); };
  auto fetch = [&] { alu(aluenc(0, 0, 0, 0, 1)); alu(aluenc(0, 2, 0)); };
  auto load = [&](int v) {
    const SVal &x = p.v[v];
    if (slot[v] >= 0) { lit(slot[v], scr); fetch(); }
    else if (x.konst) lit(x.cval, x.sym);
    else { const SVal &h = p.v[x.homeaddr]; lit(h.cval, h.sym); fetch(); }
  };
  for (size_t i = p.D.size(); i-- > 0;) save(p.D[i]);
  for (size_t i = p.R.size(); i-- > 0;) { alu(aluenc(0, 2, 1, 0, 0, 1)); save(p.R[i]); }
  for (int v = 0; v < NV; v++) if (used[v] && !p.v[v].konst && p.v[v].homeaddr >= 0 && p.v[v].homestore < 0 && p.v[v].homekill >= 0 && slot[v] < 0) { load(v); save(v); }
  vector<char> done(NN, 0); vector<int> cu(NN, -1); for (int i = 0; i < NN; i++) if (p.n[i].carry >= 0) cu[p.n[i].carry] = i;
  vector<int> def(NV, -1); for (int i = 0; i < NN; i++) { if (p.n[i].res >= 0) def[p.n[i].res] = i; if (p.n[i].res2 >= 0) def[p.n[i].res2] = i; }
  auto ready = [&](int i) { if (p.n[i].carry >= 0) return false; for (int j = 0; j < NN; j++) if ((p.n[i].pred[j >> 6] >> (j & 63) & 1) && !done[j]) return false; for (int a : p.n[i].a) if (def[a] >= 0 && !done[def[a]]) return false; return true; };
  for (;;) { int i0 = -1; bool left = false; for (int j = 0; j < NN && i0 < 0; j++) if (!done[j]) { left = true; if (ready(j)) i0 = j; } if (!left) break; if (i0 < 0) { if (getenv("MISER16DBG")) for (int j = 0; j < NN; j++) if (!done[j]) { fprintf(stderr, " n%d op%d res %d,%d carry %d pred %llx args", j, p.n[j].op, p.n[j].res, p.n[j].res2, p.n[j].carry, (long long)p.n[j].pred[0]); for (int a : p.n[j].a) fprintf(stderr, " %d(def %d)", a, def[a]); fprintf(stderr, "\n"); } if (getenv("MISER16DBG")) fprintf(stderr, "naive gives up 1\n"); return Solution(); } for (int i = i0; i >= 0 && !done[i];) {
    const SNode &n = p.n[i];
    if (n.carry < 0) for (int k = cu[i]; k >= 0; k = cu[k]) for (int a : p.n[k].a) if (p.v[a].konst && p.v[a].words == 3 && slot[a] < 0) { slot[a] = ns++; lit(p.v[a].cval, p.v[a].sym); lit(slot[a], scr); alu(aluenc(0, 1, 3, 1)); drop(); }
    done[i] = 1;
    switch (n.op) {
    case O_CALL: case O_ICALL: { for (int a : n.a) load(a); MI m{MI_CALL}; m.sym = n.sym; m.enc = (u16)(n.a.size() << 8 | n.nres); c.push_back(m); if (n.nres > 1) { if (n.res2 >= 0) save(n.res2); else drop(); } if (n.nres > 0) { if (n.res >= 0) save(n.res); else drop(); } break; }
    case O_LOAD: load(n.a[0]); fetch(); save(n.res); break;
    case O_STORE: load(n.a[1]); load(n.a[0]); alu(aluenc(0, 1, 3, 1)); drop(); break;
    case O_MULLO: case O_MULHI: load(n.a[0]); load(n.a[1]); alu(aluenc(0, 0, 0, 1, 1, n.op == O_MULHI, 0, 1)); alu(aluenc(0, 2, 3)); save(n.res); break;
    default: {
      static const int code[][4] = {{O_ADD, 1, 0, 3}, {O_SUB, 1, 1, 3}, {O_ADDC, 1, 2, 3}, {O_SUBC, 1, 3, 3}, {O_AND, 0, 3, 3}, {O_OR, 0, 4, 3}, {O_XOR, 0, 5, 3}, {O_LTS, 3, 1, 3}, {O_LTU, 3, 3, 3}, {O_NOT, 0, 6, 0}, {O_SHR1, 2, 0, 0}, {O_SAR1, 2, 1, 0}, {O_EQZ, 3, 5, 0}, {O_NEZ, 3, 7, 0}};
      const int *cd = nullptr; for (auto &x : code) if (x[0] == n.op) cd = x;
      if (!cd) { if (getenv("MISER16DBG")) fprintf(stderr, "naive gives up 2\n"); return Solution(); }
      for (int a : n.a) load(a);
      alu(aluenc(cd[1], cd[2], cd[3])); save(n.res);
    }
    }
    i = cu[i];
  } }
  vector<int> D, R;
  if (p.gk >= G_EXACT) { D = p.gD; R = p.gR; }
  else if (p.gk == G_CLEAN) { R = p.mustR; D = p.need; for (int v : R) { auto it = std::find(D.begin(), D.end(), v); if (it != D.end()) D.erase(it); } }
  else { set<int> s; for (int v : p.need) if (!p.v[v].konst) s.insert(v); D.assign(s.begin(), s.end()); }
  for (int v : R) { load(v); lit(0, nullptr); alu(aluenc(0, 0, 3, 0, 0, 0, 1)); drop(); }
  for (int v : D) load(v);
  if (p.cond >= 0) load(p.cond);
  if (p.gk == G_RET) alu(aluenc(0, 0, 0, 0, 0, 0, 0, 0, 1));
  for (auto &m : c) sol.cost = 0;
  for (auto &m : c) sol.cost += m.k == MI_LIT && !m.sym ? litwords(m.val) : 1;
  scr->size = std::max(scr->size, ns); sol.D = D; sol.R = R; sol.ok = true;
  return sol;
}
