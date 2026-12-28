// miser16cc: loop optimization and jump threading on the SSA form. Included by opt.cpp.
namespace {
struct Loops : Opt {
  Loops(Func &f) : Opt(f) {}
  struct L { int h = -1; set<int> body; int pre = -1, latch = -1; bool nested = false; };
  vector<int> order, idx, dom; map<int, L> loops; vector<int> inner;    // inner: headers, innermost first

  bool dominates(int a, int b) { while (b != a && b > 0 && idx[b] > idx[a]) b = dom[b]; return a == b; }
  void analyze() {
    int n = (int)f.b.size(); order = rpo(); idx.assign(n, -1); for (size_t i = 0; i < order.size(); i++) idx[order[i]] = (int)i;
    dom.assign(n, -1); dom[0] = 0; bool ch = true;
    while (ch) { ch = false; for (int b : order) { if (!b) continue; int d = -1; for (int p : f.b[b].preds) if (idx[p] >= 0 && dom[p] >= 0) { if (d < 0) d = p; else { int x = d, y = p; while (x != y) { while (idx[x] > idx[y]) x = dom[x]; while (idx[y] > idx[x]) y = dom[y]; } d = x; } } if (d != dom[b]) { dom[b] = d; ch = true; } } }
    loops.clear();
    for (int b : order) succs(f.b[b].term, [&](int h) {
      if (!dominates(h, b)) return;
      L &l = loops[h]; l.h = h; l.latch = l.body.empty() ? b : -1; l.body.insert(h); vector<int> st; if (l.body.insert(b).second) st.push_back(b);
      while (!st.empty()) { int q = st.back(); st.pop_back(); for (int p : f.b[q].preds) if (idx[p] >= 0 && l.body.insert(p).second) st.push_back(p); }
    });
    inner.clear(); for (auto &l : loops) { inner.push_back(l.first); for (auto &m : loops) if (m.first != l.first && l.second.body.count(m.first)) l.second.nested = true; }
    std::sort(inner.begin(), inner.end(), [&](int a, int b) { size_t x = loops[a].body.size(), y = loops[b].body.size(); return x != y ? x < y : a < b; });
  }
  // one block in front of every loop
  bool preheader(L &l) {
    if (l.pre >= 0) return true; vector<int> out; for (int p : f.b[l.h].preds) if (!l.body.count(p)) out.push_back(p);
    if (out.empty() || l.h == 0) return false;
    if (out.size() == 1 && f.b[out[0]].term.k == T_JMP) { l.pre = out[0]; return true; }
    int n = (int)f.b.size(); f.b.emplace_back(); Block &N = f.b[n]; N.term.k = T_JMP; N.term.t = l.h; N.depth = 0;
    for (int v : f.b[l.h].phis) if (f.v[v].op == O_PHI) {
      vector<int> a; for (int p : out) a.push_back(f.v[v].a[pidx(l.h, p)]);
      int x = f.add(n, O_PHI, a); f.v[v].a.push_back(x);
    }
    for (int p : out) { Term &t = f.b[p].term; if (t.t == l.h) t.t = n; if (t.f == l.h) t.f = n; for (int &x : t.tbl) if (x == l.h) x = n; f.b[n].preds.push_back(p); removeEdge(p, l.h); }
    f.b[l.h].preds.push_back(n); l.pre = n; idx.push_back(-1); dom.push_back(-1);
    for (auto &m : loops) if (m.first != l.h && m.second.body.count(l.h)) m.second.body.insert(n);
    return true;
  }
  int pidx(int s, int p) { auto &q = f.b[s].preds; return (int)(std::find(q.begin(), q.end(), p) - q.begin()); }
  int emit(int b, Op o, vector<int> a, int imm = 0, Sym *s = nullptr) {
    static const set<int> two{O_ADD, O_SUB, O_AND, O_OR, O_XOR, O_MUL, O_SHL};
    if (two.count(o) && isk(a[0]) && isk(a[1])) { int x = kv(a[0]), y = kv(a[1]); return K(o == O_ADD ? x + y : o == O_SUB ? x - y : o == O_AND ? x & y : o == O_OR ? x | y : o == O_XOR ? x ^ y : o == O_MUL ? x * y : x << (y & 15)); }
    if (o == O_ADD) { if (isk(a[0])) std::swap(a[0], a[1]); if (isk(a[1]) && !kv(a[1])) return a[0]; if (isk(a[1]) && f.v[a[0]].op == O_GADDR) return mkleaf(O_GADDR, (f.v[a[0]].imm + kv(a[1])) & 0xffff, f.v[a[0]].sym); }
    if (o == O_MUL && isk(a[1]) && kv(a[1]) == 1) return a[0];
    if (o == O_MUL && isk(a[0]) && kv(a[0]) == 0) return a[0];
    int v = f.add(-1, o, std::move(a), imm, s); f.v[v].blk = b; f.b[b].ins.push_back(v); return v;
  }
  bool inv(const L &l, int v) { return leaf(f.v[v]) || !l.body.count(f.v[v].blk); }
  int defblk(int v) { return f.v[v].blk; }

  // ---- SSA repair: v got further definitions; defs says what holds at the end of those blocks ----
  void repair(int v, const map<int, int> &defs) {
    map<int, int> st;
    std::function<int(int)> atstart, atend = [&](int b) { auto it = defs.find(b); return it != defs.end() ? it->second : atstart(b); };
    atstart = [&](int b) -> int {
      auto it = st.find(b); if (it != st.end()) return it->second;
      auto &pr = f.b[b].preds; if (pr.empty()) return st[b] = K(0);
      if (pr.size() == 1) { int x = atend(pr[0]); return st[b] = x; }
      int p = f.add(b, O_PHI); st[b] = p; vector<int> a; for (size_t k = 0; k < f.b[b].preds.size(); k++) a.push_back(atend(f.b[b].preds[k])); f.v[p].a = a; return p;
    };
    size_t nb = f.b.size();
    for (size_t b = 0; b < nb; b++) {
      if (f.b[b].dead) continue;
      vector<int> ph = f.b[b].phis;
      for (int p : ph) if (f.v[p].op == O_PHI && p != v) for (size_t k = 0; k < f.v[p].a.size(); k++) if (f.v[p].a[k] == v && !defs.count(f.b[b].preds[k])) { int x = atend(f.b[b].preds[k]); f.v[p].a[k] = x; }
      if (defs.count((int)b)) continue;
      bool u = false; for (int i : f.b[b].ins) for (int a : f.v[i].a) u |= a == v; if (f.b[b].term.c == v) u = true; for (int x : f.b[b].term.vals) u |= x == v;
      if (!u) continue;
      int x = atstart((int)b); if (x == v) continue;
      for (int i : f.b[b].ins) for (int &a : f.v[i].a) if (a == v) a = x;
      if (f.b[b].term.c == v) f.b[b].term.c = x; for (int &y : f.b[b].term.vals) if (y == v) y = x;
    }
  }
  int cloneins(int v, int b, map<int, int> &m) {
    Ins c = f.v[v]; for (int &a : c.a) { auto it = m.find(a); if (it != m.end()) a = it->second; }
    c.blk = b; f.v.push_back(c); int n = (int)f.v.size() - 1; f.b[b].ins.push_back(n); m[v] = n; return n;
  }
  static bool folds(Op o) { return o == O_ADD || o == O_SUB || o == O_AND || o == O_OR || o == O_XOR || o == O_LTS || o == O_LTU || o == O_EQZ || o == O_NEZ || o == O_NOT || o == O_SHR1; }
  // value of v as a constant once the values in m are known (-1: not a constant)
  int evalk(int v, const map<int, int> &m, int d = 5) {
    auto it = m.find(v); if (it != m.end()) v = it->second; const Ins &i = f.v[v];
    if (i.op == O_CONST) return kv(v); if (!d || !folds(i.op)) return -1;
    int x = evalk(i.a[0], m, d - 1), y = i.a.size() > 1 ? evalk(i.a[1], m, d - 1) : 0;
    if (i.op == O_AND && (x == 0 || y == 0)) return 0;
    if (x < 0 || y < 0) return -1;
    switch (i.op) { case O_ADD: return (x + y) & 0xffff; case O_SUB: return (x - y) & 0xffff; case O_AND: return x & y; case O_OR: return x | y; case O_XOR: return x ^ y; case O_LTS: return sx16(x) < sx16(y); case O_LTU: return x < y; case O_EQZ: return x == 0; case O_NEZ: return x != 0; case O_NOT: return ~x & 0xffff; case O_SHR1: return x >> 1; default: return -1; }
  }

  // ---- 32-bit counters that cannot leave 16 bits ----
  void zerohis(int h, set<int> &out, int d = 6) {
    if (!d || !out.insert(h).second) return; const Ins &i = f.v[h];
    if (i.op == O_ADDC) { zerohis(i.a[0], out, d - 1); zerohis(i.a[1], out, d - 1); }
    if (i.op == O_RES && f.v[i.a[0]].op == O_CALL && f.v[i.a[0]].sym->name == "__mul32") { zerohis(f.v[i.a[0]].a[1], out, d - 1); zerohis(f.v[i.a[0]].a[3], out, d - 1); }
  }
  bool only_header_exit(const L &l) { for (int b : l.body) if (b != l.h) { bool out = f.b[b].term.k == T_RET; succs(f.b[b].term, [&](int s) { out |= !l.body.count(s); }); if (out) return false; } return true; }
  bool narrow() {
    analyze(); bool any = false; vector<std::function<void()>> todo;
    struct IV { int l, h, l2, h2, Nl, Nh, test; bool k; }; map<int, IV> ivs;
    for (auto &pl : loops) {
      L &l = pl.second; Block &H = f.b[l.h]; if (l.latch < 0 || H.preds.size() != 2 || H.term.k != T_BR || !l.body.count(H.term.t) || l.body.count(H.term.f)) continue;
      const Ins &t = f.v[H.term.c]; if (t.op != O_CALL || !t.pure || (t.sym->name != "__ltu32" && t.sym->name != "__lts32")) continue;
      int kl = pidx(l.h, l.latch), kp = 1 - kl; IV iv; iv.l = t.a[0]; iv.h = t.a[1]; iv.Nl = t.a[2]; iv.Nh = t.a[3]; iv.test = H.term.c;
      auto isphi = [&](int v) { return f.v[v].op == O_PHI && f.v[v].blk == l.h; };
      if (!isphi(iv.l) || !isphi(iv.h) || !inv(l, iv.Nl) || !inv(l, iv.Nh)) continue;
      iv.l2 = f.v[iv.l].a[kl]; iv.h2 = f.v[iv.h].a[kl]; int il = f.v[iv.l].a[kp], ih = f.v[iv.h].a[kp];
      const Ins &a = f.v[iv.l2], &c = f.v[iv.h2];
      if (!isk(il) || !isk(ih) || kv(ih)) continue;
      if (a.op != O_ADD || a.a[0] != iv.l || !isk(a.a[1]) || kv(a.a[1]) != 1 || c.op != O_ADDC || c.a[0] != iv.h || !isk(c.a[1]) || kv(c.a[1]) || c.a[2] != iv.l2) continue;
      iv.k = isk(iv.Nl) && isk(iv.Nh) && !kv(iv.Nh) && kv(il) <= kv(iv.Nl);
      if (!iv.k && kv(il)) continue;
      ivs[l.h] = iv;
    }
    // a block that runs in every pass of the loop, directly or as the first pass of an inner loop with the same limit
    auto each = [&](const L &l, const IV &iv, int b) {
      if (!l.body.count(b) || !only_header_exit(l)) return false;
      if (dominates(b, l.latch)) return true;
      for (auto &pm : ivs) { const L &m = loops[pm.first]; if (m.h == l.h || !l.body.count(m.h) || !m.body.count(b)) continue;
        if (pm.second.Nl == iv.Nl && pm.second.Nh == iv.Nh && dominates(m.h, l.latch) && dominates(b, m.latch) && only_header_exit(m)) return true; }
      return false;
    };
    vector<pair<int, set<int>>> facts;
    for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead) for (int v : f.b[b].ins) if (f.v[v].op == O_ASSUME) { set<int> s; zerohis(f.v[v].a[0], s); facts.push_back({(int)b, s}); }
    vector<int> hit;
    for (auto &pi : ivs) {
      const IV &iv = pi.second; bool ok = iv.k;
      for (auto &q : facts) if (!ok && q.second.count(iv.h) && each(loops[pi.first], iv, q.first)) ok = true;
      if (ok) hit.push_back(pi.first);
    }
    if (getenv("MISER16LOOP")) { for (auto &q : ivs) fprintf(stderr, "iv b%d v%d v%d ohe %d\n", q.first, q.second.l, q.second.h, only_header_exit(loops[q.first])); for (auto &q : facts) { fprintf(stderr, "fact b%d:", q.first); for (int x : q.second) fprintf(stderr, " v%d", x); fprintf(stderr, "\n"); } for (int h : hit) fprintf(stderr, "hit b%d\n", h); }
    for (int h : hit) {
      const IV &iv = ivs[h]; Block &H = f.b[h]; curins = &H.ins; curb = h; pos = (int)H.ins.size();
      f.b[h].term.c = mk(iv.k ? O_LTU : O_XOR, {iv.l, iv.Nl}); replace(iv.h, K(0)); replace(iv.h2, K(0)); f.v[iv.h].op = O_NOP; f.v[iv.h].a.clear(); f.v[iv.h2].op = O_NOP; f.v[iv.h2].a.clear(); any = true;
    }
    rewrite(); return any;
  }
  void dropassume() { for (auto &b : f.b) for (int v : b.ins) if (f.v[v].op == O_ASSUME) { f.v[v].op = O_NOP; f.v[v].a.clear(); } }

  // loops that run exactly once, and counters that always agree
  bool once() {
    analyze(); bool any = false;
    for (int h : inner) {
      L &l = loops[h]; if (l.latch < 0 || f.b[h].preds.size() < 2) continue; int kl = pidx(h, l.latch); map<int, int> m;
      // Multiple entry edges are fine if they all supply the same initial value.
      for (int v : f.b[h].phis) if (f.v[v].op == O_PHI) {
        const auto &args = f.v[v].a;
        int a = args[kl ? 0 : 1];
        if (!isk(a)) continue;
        bool same = true;
        for (int j = 0; j < (int)args.size(); ++j) if (j != kl && args[j] != a) same = false;
        if (same) m[v] = a;
      }
      Term &t = f.b[l.latch].term; if (t.k != T_BR || (t.t != h && t.f != h)) continue;
      int c = evalk(t.c, m); if (c < 0 || (c ? t.t : t.f) == h) continue;
      int e = c ? t.t : t.f; removeEdge(l.latch, h); t.k = T_JMP; t.t = e; t.f = -1; t.c = -1; changed = true; return true;
    }
    for (int h : inner) {
      L &l = loops[h]; if (l.latch < 0 || f.b[h].preds.size() != 2) continue; int kl = pidx(h, l.latch); auto &ph = f.b[h].phis;
      for (size_t i = 0; i < ph.size(); i++) for (size_t j = i + 1; j < ph.size(); j++) {
        int p = ph[i], q = ph[j]; if (f.v[p].op != O_PHI || f.v[q].op != O_PHI || f.v[p].a[1 - kl] != f.v[q].a[1 - kl]) continue;
        const Ins &a = f.v[f.v[p].a[kl]], &b = f.v[f.v[q].a[kl]]; if (a.op != O_ADD || b.op != O_ADD || a.a[0] != p || b.a[0] != q || a.a[1] != b.a[1] || a.a[1] == p || a.a[1] == q) continue;
        int na = f.v[p].a[kl], nb = f.v[q].a[kl]; if (!dominates(a.blk, b.blk)) { if (dominates(b.blk, a.blk)) std::swap(p, q), std::swap(na, nb); else continue; }
        count(); if (carryused[na] || carryused[nb]) continue;
        if (f.v[na].blk == f.v[nb].blk) { auto &in = f.b[f.v[na].blk].ins; auto ia = std::find(in.begin(), in.end(), na), ib = std::find(in.begin(), in.end(), nb); if (ib < ia) { std::swap(p, q); std::swap(na, nb); } }
        replace(q, p); replace(nb, na); f.v[q].op = O_NOP; f.v[q].a.clear(); f.v[nb].op = O_NOP; f.v[nb].a.clear(); rewrite(); any = true;
      }
    }
    return any;
  }
  // for (unsigned char i = 0; i < 8; i++): the cut to 8 bits never does anything
  bool uncut() {
    analyze(); bool any = false;
    for (int h : inner) {
      L &l = loops[h]; if (l.latch < 0 || f.b[h].preds.size() != 2) continue; const Term &t = f.b[l.latch].term; if (t.k != T_BR || t.t != h) continue;
      const Ins &c = f.v[t.c]; if ((c.op != O_LTU && c.op != O_LTS) || !isk(c.a[1])) continue; int x = c.a[0], N = kv(c.a[1]); if (f.v[x].op != O_AND || !isk(f.v[x].a[1])) continue;
      int M = kv(f.v[x].a[1]), y = f.v[x].a[0]; if (M & (M + 1) || N > M || M > 0x7fff) continue; if (f.v[y].op != O_ADD || !isk(f.v[y].a[1]) || kv(f.v[y].a[1]) != 1) continue;
      int p = f.v[y].a[0], kl = pidx(h, l.latch); if (f.v[p].op != O_PHI || f.v[p].blk != h || f.v[p].a[kl] != x || !isk(f.v[p].a[1 - kl]) || kv(f.v[p].a[1 - kl]) >= N) continue;
      f.v[t.c].op = O_XOR; replace(x, y); f.v[x].op = O_NOP; f.v[x].a.clear(); rewrite(); any = true;
    }
    return any;
  }
  // ---- top test -> bottom test ----
  bool rotate(int lim) {
    analyze();
    for (int h : inner) {
      L &l = loops[h]; Block &H = f.b[h]; if (l.latch < 0 || l.latch == h || H.term.k != T_BR || f.b[l.latch].term.k != T_JMP) continue;
      int B = H.term.t, E = H.term.f; bool swap = false; if (l.body.count(E)) { std::swap(B, E); swap = true; } if (l.body.count(E) || !l.body.count(B) || B == h || E == h) continue;
      int n = 0; bool bad = false; for (int v : H.ins) { if (f.v[v].op == O_NOP) continue; n++; if (f.v[v].op == O_CALL && !f.v[v].pure) bad = true; if (f.v[v].op == O_ICALL) bad = true; } if (bad) continue;
      if (!preheader(l)) continue; int P = l.pre, La = l.latch; int kp = pidx(h, P), kl = pidx(h, La); if (f.b[h].preds.size() != 2) continue;
      map<int, int> mp, ml; for (int v : f.b[h].phis) if (f.v[v].op == O_PHI) { mp[v] = f.v[v].a[kp]; ml[v] = f.v[v].a[kl]; }
      int c = f.b[h].term.c; bool known = evalk(c, mp) >= 0;
      if (n > lim && !known) continue; if (n > 12) continue;
      map<int, int> ophi = ml; vector<int> hins; for (int v : f.b[h].ins) if (f.v[v].op != O_NOP) hins.push_back(v);
      for (int v : hins) cloneins(v, P, mp); for (int v : hins) cloneins(v, La, ml);
      auto get = [&](map<int, int> &m, int v) { auto it = m.find(v); return it == m.end() ? v : it->second; };
      int cp = get(mp, c), cl = get(ml, c);
      // counting up by one to a fixed limit: "different" is enough at the bottom
      if ((f.v[c].op == O_LTU || f.v[c].op == O_LTS) && !swap) {
        int x = f.v[c].a[0], N = f.v[c].a[1]; if (f.v[x].op == O_PHI && f.v[x].blk == h && inv(l, N)) { int nx = ophi[x]; if (f.v[nx].op == O_ADD && f.v[nx].a[0] == x && isk(f.v[nx].a[1]) && kv(f.v[nx].a[1]) == 1) { f.v[cl].op = O_XOR; f.v[cl].a = {nx, N}; } }
      }
      Term t; t.k = T_BR; t.t = h; t.f = E; if (swap) std::swap(t.t, t.f);
      vector<pair<int, int>> eph; int ke = pidx(E, h); for (int v : f.b[E].phis) if (f.v[v].op == O_PHI) eph.push_back({v, f.v[v].a[ke]});
      removeEdge(h, E); f.b[E].preds.push_back(P); f.b[E].preds.push_back(La); for (auto &q : eph) { f.v[q.first].a.push_back(get(mp, q.second)); f.v[q.first].a.push_back(get(ml, q.second)); }
      t.c = cp; f.b[P].term = t; t.c = cl; f.b[La].term = t; f.b[h].term = Term(); f.b[h].term.k = T_JMP; f.b[h].term.t = B;
      vector<int> hphi = f.b[h].phis; f.b[h].ins.clear();
      vector<pair<int, int>> np;
      for (int v : hins) { int q = f.add(h, O_PHI); vector<int> a(2); a[kp] = mp[v]; a[kl] = ml[v]; f.v[q].a = a; np.push_back({v, q}); }
      for (auto &q : np) replace(q.first, q.second); rewrite();
      for (int v : hphi) if (f.v[v].op == O_PHI) repair(v, {{P, get(mp, v)}, {La, get(ml, v)}, {h, v}});
      for (auto &q : np) { f.v[q.first].op = O_NOP; f.v[q.first].a.clear(); repair(q.second, {{P, find(mp[q.first])}, {La, find(ml[q.first])}, {h, q.second}}); }
      return true;
    }
    return false;
  }

  // ---- branches whose outcome is known along one way in ----
  bool thread(int lim) {
    analyze();
    for (int J : order) {
      Block &B = f.b[J]; if (B.dead || B.term.k != T_BR || loops.count(J) || B.preds.size() < 2 || J == 0) continue;
      int n = 0; bool ph = false; for (int v : B.ins) if (f.v[v].op != O_NOP) n++; for (int v : B.phis) ph |= f.v[v].op == O_PHI; if (n > lim || !ph) continue;
      for (size_t k = 0; k < B.preds.size(); k++) {
        map<int, int> m; for (int v : B.phis) if (f.v[v].op == O_PHI) m[v] = f.v[v].a[k];
        int c = evalk(B.term.c, m); if (c < 0) continue; int p = B.preds[k]; if (p == J) continue;
        int S = c ? B.term.t : B.term.f; if (S == J) continue;
        int N = (int)f.b.size(); f.b.emplace_back(); f.b[N].depth = f.b[J].depth; f.b[N].preds = {p}; f.b[N].term.k = T_JMP; f.b[N].term.t = S;
        Block &B2 = f.b[J]; vector<int> bi = B2.ins, bp = B2.phis;
        for (int v : bi) if (f.v[v].op != O_NOP) cloneins(v, N, m);
        int ks = pidx(S, J); for (int v : f.b[S].phis) if (f.v[v].op == O_PHI) { int a = f.v[v].a[ks]; auto it = m.find(a); f.v[v].a.push_back(it == m.end() ? a : it->second); } f.b[S].preds.push_back(N);
        Term &t = f.b[p].term; if (t.t == J) t.t = N; if (t.f == J) t.f = N; for (int &x : t.tbl) if (x == J) x = N;
        removeEdge(p, J);
        for (auto *l : {&bp, &bi}) for (int v : *l) if (f.v[v].op != O_NOP && m.count(v)) repair(v, {{J, v}, {N, m[v]}});
        return true;
      }
    }
    return false;
  }

  // ---- invariant code, strength reduction ----
  int uses_in(const L &l, int v) { int n = 0; for (int b : l.body) { for (auto *q : {&f.b[b].phis, &f.b[b].ins}) for (int i : *q) for (int a : f.v[i].a) n += a == v; n += f.b[b].term.c == v; for (int x : f.b[b].term.vals) n += x == v; } return n; }
  // b runs whenever the loop is entered
  bool always(const L &l, int b) {
    if (b == l.h) return true; if (l.latch < 0 || !dominates(b, l.latch)) return false;
    for (int x : l.body) if (x != l.latch) { bool out = f.b[x].term.k == T_RET; succs(f.b[x].term, [&](int s) { out |= !l.body.count(s); }); if (out) return false; }
    return true;
  }
  bool licm() {
    analyze(); bool any = false; count();
    for (int h : inner) {
      L &l = loops[h]; if (!preheader(l)) continue; bool call = false; vector<int> st;
      for (int b : l.body) for (int v : f.b[b].ins) { const Ins &i = f.v[v]; if ((i.op == O_CALL && !i.pure) || i.op == O_ICALL) call = true; if (i.op == O_STORE) st.push_back(v); }
      vector<int> bl(l.body.begin(), l.body.end()); std::sort(bl.begin(), bl.end(), [&](int a, int b) { return idx[a] < idx[b]; });
      for (int b : bl) {
        if (idx[b] < 0) continue; vector<int> keep;
        for (int v : f.b[b].ins) {
          Ins &i = f.v[v]; bool ok = i.op != O_NOP && i.op != O_ASSUME && i.op != O_PARAM && (is_pure(i)) && i.op != O_ADDC && i.op != O_SUBC && !carryused[v] && !i.a.empty();
          for (int a : i.a) ok = ok && inv(l, a);
          if (ok && i.op == O_RES) { ok = f.v[i.a[0]].pure; }
          else if (ok && i.op == O_LOAD) { ok = !call && !i.vol && (leaf(f.v[i.a[0]]) ? f.v[i.a[0]].op == O_GADDR : always(l, b)); for (int s : st) if (ok && alias(f.v[s].a[0], i.a[0]) && !noalias(f.v[s], i)) ok = false; }
          else if (ok && !(i.op == O_CALL || i.op == O_MUL || i.op == O_SHL || i.op == O_SHR || i.op == O_SAR || i.op == O_MULLO || i.op == O_MULHI)) {
            int die = 0, nl = 0; for (int a : i.a) if (!leaf(f.v[a])) { nl++; die += uses_in(l, a) == 1; } if (nl == 2 && i.a[0] == i.a[1]) die = uses_in(l, i.a[0]) == 2; ok = die > 0;
          }
          if (!ok) { keep.push_back(v); continue; }
          i.blk = l.pre; f.b[l.pre].ins.push_back(v); any = true;
        }
        f.b[b].ins = keep;
      }
    }
    if (any) changed = true;
    return any;
  }
  // memory words that a loop reads and writes in one block stay in a value
  bool promote() {
    analyze();
    for (int h : inner) {
      L &l = loops[h]; if (l.latch < 0 || f.b[l.latch].term.k != T_BR || f.b[h].preds.size() != 2) continue; int La = l.latch;
      bool one = true; for (int b : l.body) if (b != La) { if (f.b[b].term.k == T_RET) one = false; succs(f.b[b].term, [&](int s) { if (!l.body.count(s)) one = false; }); } if (!one) continue;
      map<int, vector<int>> ac; vector<int> all; bool call = false;
      for (int b : l.body) for (int v : f.b[b].ins) { const Ins &i = f.v[v]; if ((i.op == O_CALL && !i.pure) || i.op == O_ICALL) call = true; if (i.op == O_LOAD || i.op == O_STORE) { all.push_back(v); if (i.vol) continue; if (inv(l, i.a[0])) ac[i.a[0]].push_back(v); } }
      if (call) continue;
      for (auto &q : ac) {
        int b = f.v[q.second[0]].blk; bool ok = dominates(b, La), st = false; for (auto &m : loops) if (m.first != h && l.body.count(m.first) && m.second.body.count(b)) ok = false;
        set<int> own(q.second.begin(), q.second.end()); for (int v : q.second) { if (f.v[v].blk != b) ok = false; st |= f.v[v].op == O_STORE; }
        if (isk(q.first) && kv(q.first) >= 0x8000) ok = false;
        for (int v : all) if (ok && !own.count(v) && alias(f.v[v].a[0], q.first) && !noalias(f.v[v], f.v[q.second[0]])) ok = false;
        if (!ok || !st || !preheader(l)) continue;
        uint8_t tc = f.v[q.second[0]].tc; for (int v : q.second) if (f.v[v].tc != tc) tc = 0;
        int x0 = emit(l.pre, O_LOAD, {q.first}); f.v[x0].tc = tc; int ph = f.add(h, O_PHI); int cur = ph; vector<int> keep;
        vector<int> bi = f.b[b].ins;
        for (int v : bi) { if (!own.count(v)) { keep.push_back(v); continue; } if (f.v[v].op == O_LOAD) replace(v, cur); else cur = f.v[v].a[1]; f.v[v].op = O_NOP; f.v[v].a.clear(); }
        f.b[b].ins = keep; cur = find(cur); vector<int> a(2); a[pidx(h, l.pre)] = x0; a[pidx(h, La)] = cur; f.v[ph].a = a; rewrite();
        // store on the way out
        Term &t = f.b[La].term; int E = l.body.count(t.t) ? t.f : t.t; int N = (int)f.b.size(); f.b.emplace_back(); Term &t2 = f.b[La].term; if (t2.t == E) t2.t = N; else t2.f = N;
        f.b[N].term.k = T_JMP; f.b[N].term.t = E; f.b[N].preds = {La}; f.b[E].preds[pidx(E, La)] = N; int s = emit(N, O_STORE, {q.first, find(cur)}); f.v[s].tc = tc;
        changed = true; return true;
      }
    }
    return false;
  }
  bool reduce() {
    analyze(); count();
    for (int h : inner) {
      L &l = loops[h]; if (l.latch < 0 || f.b[h].preds.size() != 2 || !preheader(l)) continue;
      int kp = pidx(h, l.pre), kl = pidx(h, l.latch);
      if (kp < 0 || kl < 0 || kp == kl) continue;
      vector<int> ph; for (int v : f.b[h].phis) if (f.v[v].op == O_PHI) ph.push_back(v);
      for (int p : ph) {
        int nx = f.v[p].a[kl], init = f.v[p].a[kp]; if (f.v[nx].op != O_ADD || carryused[nx] || !l.body.count(f.v[nx].blk)) continue;
        int step = f.v[nx].a[0] == p ? f.v[nx].a[1] : f.v[nx].a[1] == p ? f.v[nx].a[0] : -1; if (step < 0 || step == p || !inv(l, step)) continue;
        bool sk = isk(step);
        // a loop that counts down to zero and loads through a pointer stepping by one: compare the pointer with its end (jna does both)
        if (O.has_a && sk && (kv(step) & 0xffff) == 0xffff && f.b[l.latch].term.k == T_BR && f.b[l.latch].term.t == h &&
            ((f.b[l.latch].term.c == nx && nuse[p] == 1 && nuse[nx] == 2) || (f.b[l.latch].term.c == p && nuse[p] == 2 && nuse[nx] == 1))) {   // do ... while (--n) or while (n--)
          bool plain = true, post = f.b[l.latch].term.c == p; for (int b : l.body) { if (b != h && loops.count(b)) plain = false; for (int i : f.b[b].ins) if (f.v[i].op == O_CALL) plain = false; }
          for (int p2 : ph) {
            if (!plain || p2 == p) continue; int n2 = f.v[p2].a[kl]; if (f.v[n2].op != O_ADD || carryused[n2] || !l.body.count(f.v[n2].blk) || f.v[n2].a[0] != p2 || !isk(f.v[n2].a[1]) || kv(f.v[n2].a[1]) != 1) continue;
            bool load = false, only = true;
            for (int b : l.body) { for (auto *q : {&f.b[b].phis, &f.b[b].ins}) for (int i : *q) if (f.v[i].op != O_NOP && i != n2) for (int a : f.v[i].a) if (a == p2) { if (f.v[i].op == O_LOAD && !f.v[i].vol) load = true; else only = false; } if (f.b[b].term.c == p2) only = false; }
            if (!load || !only) continue;
            int end = emit(l.pre, O_ADD, {f.v[p2].a[kp], post ? emit(l.pre, O_ADD, {init, K(1)}) : init}); int t = f.add(l.latch, O_XOR, {n2, end}); f.b[l.latch].term.c = t;
            rewrite(); changed = true; return true;
          }
        }
        // A zero-based counter used only for i != end can instead count
        // down from end. The header still runs first, so zero trips stay zero.
        const Term &header = f.b[h].term;
        if (O.maxsw && header.k == T_BR && l.body.count(header.t) &&
            !l.body.count(header.f) && sk && kv(step) == 1 && isk(init) && kv(init) == 0 &&
            nuse[p] == 2 && nuse[nx] == 1 && nuse[header.c] == 1) {
          const Ins &cmp = f.v[header.c];
          if (cmp.op == O_XOR && (cmp.a[0] == p || cmp.a[1] == p)) {
            int end = cmp.a[cmp.a[0] == p ? 1 : 0];
            if (inv(l, end)) {
              f.v[p].a[kp] = end;
              f.v[nx].a = {p, K(-1)};
              f.b[h].term.c = p;
              rewrite(); changed = true; return true;
            }
          }
        }
        // users of the counter
        struct U { int v; int blk; }; vector<int> up, un; bool other = false; int test = -1;
        for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead) {
          bool in = l.body.count((int)b);
          for (auto *q : {&f.b[b].phis, &f.b[b].ins}) for (int i : *q) { if (f.v[i].op == O_NOP) continue; for (int a : f.v[i].a) { if (a == p && i != nx) { if (in) up.push_back(i); else other = true; } if (a == nx && i != p) { if (in) un.push_back(i); else other = true; } } }
          for (int x : f.b[b].term.vals) if (x == p || x == nx) other = true; if (f.b[b].term.c == p || f.b[b].term.c == nx) other = true;
        }
        const Term &lt = f.b[l.latch].term;
        if (un.size() == 1 && lt.k == T_BR && un[0] == lt.c && f.v[lt.c].op == O_XOR && f.v[un[0]].blk == l.latch && lt.t == h && nuse[lt.c] == 1) { int N = f.v[lt.c].a[0] == nx ? f.v[lt.c].a[1] : f.v[lt.c].a[0]; if (inv(l, N)) test = lt.c; }
        bool nxother = !un.empty() && test < 0;
        int limit = test >= 0 ? (f.v[test].a[0] == nx ? f.v[test].a[1] : f.v[test].a[0]) : -1;
        // scaled copies of the counter: p * k
        for (int u : up) if ((f.v[u].op == O_MUL && inv(l, f.v[u].a[0] == p ? f.v[u].a[1] : f.v[u].a[0]) && !(f.v[u].a[0] == p && f.v[u].a[1] == p)) || (f.v[u].op == O_SHL && f.v[u].a[0] == p && isk(f.v[u].a[1]) && kv(f.v[u].a[1]) < 16)) {
          int k = f.v[u].op == O_SHL ? K(1 << kv(f.v[u].a[1])) : f.v[u].a[0] == p ? f.v[u].a[1] : f.v[u].a[0];
          int i0 = emit(l.pre, O_MUL, {init, k}), s = isk(step) && kv(step) == 1 ? k : emit(l.pre, O_MUL, {step, k});
          int q = f.add(h, O_PHI); int qn = f.add(-1, O_ADD, {q, s}); f.v[qn].blk = f.v[nx].blk; auto &ni = f.b[f.v[nx].blk].ins; ni.insert(std::find(ni.begin(), ni.end(), nx), qn);
          vector<int> a(2); a[kp] = i0; a[kl] = qn; f.v[q].a = a; replace(u, q); f.v[u].op = O_NOP; f.v[u].a.clear();
          if (test >= 0 && !other && up.size() == 1 && isk(k)) {
            // Odd factors preserve equality modulo 65536. An even
            // factor can reach the scaled limit early, so keep the
            // original test unless the trip spans at most one turn.
            int factor = sx16(kv(k));
            bool exact = (factor & 1) != 0;
            if (!exact && factor && sk && isk(init) && isk(limit)) {
              int stride = sx16(kv(step));
              int distance = kv(limit) - kv(init);
              if (stride < 0) distance = -distance;
              distance &= 0xffff;
              exact = stride && distance && distance % stride == 0 &&
                      distance * std::abs(factor) <= 65536;
            }
            if (exact) {
              int end = emit(l.pre, O_MUL, {limit, k});
              f.v[test].a = {qn, end};
            }
          }
          rewrite(); changed = true; return true;
        }
        // sums of the counter and invariant values
        struct D { int v; vector<int> inv; }; vector<D> der; std::function<void(int, vector<int>)> walk = [&](int v, vector<int> iv) {
          bool stop = false; vector<int> us; for (int b : l.body) { for (auto *q : {&f.b[b].phis, &f.b[b].ins}) for (int i : *q) for (int a : f.v[i].a) if (a == v && !(v == p && i == nx)) us.push_back(i); if (f.b[b].term.c == v) stop = true; }
          for (size_t b = 0; b < f.b.size() && !stop; b++) if (!f.b[b].dead && !l.body.count((int)b)) { for (auto *q : {&f.b[b].phis, &f.b[b].ins}) for (int i : *q) for (int a : f.v[i].a) stop |= a == v; for (int x : f.b[b].term.vals) stop |= x == v; stop |= f.b[b].term.c == v; }
          for (int u : us) { const Ins &i = f.v[u]; if (i.op == O_ADD && !carryused[u] && i.a[0] != i.a[1]) { int o = i.a[0] == v ? i.a[1] : i.a[0]; if (inv(l, o) && !isk(o)) { vector<int> n = iv; n.push_back(o); walk(u, n); continue; } } stop = true; }
          if (stop && v != p) der.push_back({v, iv}); if (stop && v == p) other = true;
        };
        walk(p, {});
        if (!der.empty() && der.size() <= 4) {
          size_t big = 0; bool loads = sk && kv(step) == 1; for (auto &d : der) { big = std::max(big, d.inv.size()); for (int b : l.body) for (int i : f.b[b].ins) for (int a : f.v[i].a) if (a == d.v && !(f.v[i].op == O_LOAD && !f.v[i].vol)) loads = false; }
          // Shifting both sides of the equality test by the same base
          // preserves it modulo 65536, including strides larger than one.
          bool dead = !other && !nxother && (un.empty() || (test >= 0 && sk && (kv(step) == 1 || f.opt >= 2)));
          // Keeping the original counter and several extra pointers can
          // cost more spill code than recalculating their addresses.
          bool extra = !O.maxsw || der.size() == 1;
          if (dead || (extra && (big >= 2 || (loads && O.has_a) || !sk))) {
            int lim0 = -1; int first = -1;
            for (auto &d : der) {
              int i0 = init, lm = limit; if (d.inv.size() > 1) std::sort(d.inv.begin(), d.inv.end()); int sum = d.inv[0]; for (size_t k = 1; k < d.inv.size(); k++) sum = emit(l.pre, O_ADD, {sum, d.inv[k]});
              i0 = emit(l.pre, O_ADD, {sum, i0});
              int q = f.add(h, O_PHI); int qn = f.add(-1, O_ADD, {q, step}); f.v[qn].blk = f.v[nx].blk; auto &ni = f.b[f.v[nx].blk].ins; ni.insert(std::find(ni.begin(), ni.end(), nx), qn);
              vector<int> a(2); a[kp] = i0; a[kl] = qn; f.v[q].a = a; replace(d.v, q); f.v[d.v].op = O_NOP; f.v[d.v].a.clear();
              if (first < 0 && dead && test >= 0) { first = qn; lm = emit(l.pre, O_ADD, {sum, limit}); lim0 = lm; }
            }
            if (first >= 0) f.v[test].a = {first, lim0};
            rewrite(); changed = true; return true;
          }
        }
        // a counter that nobody reads counts down to zero
        if (up.empty() && !other && test >= 0 && sk && kv(step) == 1 && !(isk(limit) && kv(limit) == 0) && !downs.count(p)) {
          int c0 = emit(l.pre, O_SUB, {limit, init}); if (!isk(c0) && isk(init) && kv(init) == 0) c0 = limit;
          f.v[p].a[kp] = c0; f.v[nx].op = O_ADD; f.v[nx].a = {p, K(-1)}; f.b[l.latch].term.c = nx; f.v[test].op = O_NOP; f.v[test].a.clear(); downs.insert(p); rewrite(); changed = true; return true;
        }
      }
    }
    return false;
  }
  set<int> downs;
  void round() { for (int k = 0; k < 30; k++) { changed = false; peep(); dce(); cfg(); set_depths(f); cse(); dce(); if (!changed) break; } set_depths(f); }
};
} // namespace

void loopopt(Func &f) {
  Loops o(f); o.floatleaves(); o.round();
  if (getenv("MISER16LOOP")) dump(f, stderr);
  while (o.narrow()) o.round();
  o.dropassume(); o.round();
  if (!O.loops) return;
  int tl = f.hot || f.opt >= 2 ? 6 : 2, rl = f.hot || f.opt >= 2 ? 8 : 0;
  for (int k = 0; k < 40 && o.thread(tl); k++) o.round();
  for (int k = 0; k < 40 && o.rotate(rl); k++) o.round();
  for (int k = 0; k < 40 && o.once(); k++) o.round();
  for (int k = 0; k < 40 && o.thread(tl); k++) o.round();
  while (o.uncut()) o.round();
  for (int k = 0; k < 60; k++) { bool any = o.licm(); if (any) o.round(); if (o.promote()) { o.round(); continue; } if (!o.reduce()) break; o.round(); }
  for (int k = 0; k < 40 && o.once(); k++) o.round();
  o.round();
}

// ---- inlining ----
int irsize(const Func &f) { int n = 0; for (auto &b : f.b) if (!b.dead) { for (int v : b.ins) n += f.v[v].op != O_NOP && f.v[v].op != O_PARAM; n += b.term.k == T_BR; } return n; }
bool inline_call(Func &f, int v, Func &g) {
  if (g.is_asm || g.recursive || &f == &g) return false;
  // Recursive callers already have a fixed software stack frame. No
  // space was reserved for a callee's addressable locals at that point.
  if (f.recursive && !g.frame.empty()) return false;
  Ins call = f.v[v]; int B = call.blk; auto &bi = f.b[B].ins; size_t at = std::find(bi.begin(), bi.end(), v) - bi.begin(); if (at >= bi.size()) return false;
  map<Sym *, Sym *> sm; for (Sym *s : g.frame) { Sym *n = M.fresh(s->name); *n = *s; n->owner = &f; sm[s] = n; f.frame.push_back(n); }
  int base = (int)f.b.size(), cont = base + (int)g.b.size(); f.b.resize(cont + 1); map<int, int> vm;
  for (size_t x = 0; x < g.v.size(); x++) { Ins i = g.v[x]; if (i.sym && sm.count(i.sym)) i.sym = sm[i.sym]; if (i.blk >= 0) i.blk += base; if (i.op == O_PARAM) { vm[(int)x] = call.a[i.imm]; continue; } f.v.push_back(i); vm[(int)x] = (int)f.v.size() - 1; }
  auto M1 = [&](int x) { return x < 0 ? x : vm.at(x); };
  for (size_t x = 0; x < g.v.size(); x++) if (g.v[x].op != O_PARAM) for (int &a : f.v[vm[(int)x]].a) a = M1(a);
  vector<int> rets;
  for (size_t b = 0; b < g.b.size(); b++) {
    Block &N = f.b[base + b]; const Block &G = g.b[b]; N = G; if (G.dead) continue;
    N.phis.clear(); N.ins.clear(); for (int x : G.phis) N.phis.push_back(vm[x]); for (int x : G.ins) if (g.v[x].op != O_PARAM) N.ins.push_back(vm[x]);
    for (int &p : N.preds) p += base; if (N.term.t >= 0) N.term.t += base; if (N.term.f >= 0) N.term.f += base; for (int &t : N.term.tbl) t += base; N.term.c = M1(N.term.c);
    if (G.term.k == T_RET) rets.push_back((int)b);
  }
  Block &C = f.b[cont]; auto &bi2 = f.b[B].ins; C.ins.assign(bi2.begin() + at + 1, bi2.end()); bi2.resize(at); for (int x : C.ins) f.v[x].blk = cont;
  C.term = f.b[B].term; succs(C.term, [&](int s) { for (int &p : f.b[s].preds) if (p == B) p = cont; });
  f.b[B].term = Term(); f.b[B].term.k = T_JMP; f.b[B].term.t = base; f.b[base].preds.push_back(B);
  vector<vector<int>> rv(call.imm);
  for (int b : rets) { Block &N = f.b[base + b]; for (int k = 0; k < call.imm; k++) rv[k].push_back(k < (int)g.b[b].term.vals.size() ? M1(g.b[b].term.vals[k]) : M1(g.b[b].term.vals[0])); N.term = Term(); N.term.k = T_JMP; N.term.t = cont; f.b[cont].preds.push_back(base + b); }
  vector<int> res; for (int k = 0; k < call.imm; k++) { if (rets.empty()) { res.push_back(f.add(-1, O_CONST, {}, 0)); continue; } int p = f.add(cont, O_PHI, rv[k]); res.push_back(p); }
  for (size_t x = 0; x < f.v.size(); x++) if (f.v[x].op == O_RES && f.v[x].a[0] == v) { int r = res[f.v[x].imm]; f.v[x].op = O_NOP; f.v[x].a.clear(); for (auto &i : f.v) for (int &a : i.a) if (a == (int)x) a = r; for (auto &b : f.b) { if (b.term.c == (int)x) b.term.c = r; for (int &y : b.term.vals) if (y == (int)x) y = r; } }
  f.v[v].op = O_NOP; f.v[v].a.clear();
  if (call.imm) { for (auto &i : f.v) for (int &a : i.a) if (a == v) a = res[0]; for (auto &b : f.b) { if (b.term.c == v) b.term.c = res[0]; for (int &y : b.term.vals) if (y == v) y = res[0]; } }
  return true;
}
