// miser16cc: per-function code generation. Values that live across blocks stay on the stacks in a layout
// agreed per block, or get a word of memory (a "home"), or, for one pointer per loop, live in A.
#include "cg.hpp"
#include <cmath>

struct Lay { vector<int> D, R; int A = -1; bool set = false; };
struct Config {
  map<int, int> home;                 // value -> web
  map<int, int> aphi;                 // loop header -> phi kept in A
  map<int, Lay> force;                // block -> layout to use instead of the first one found
  int beam = 60;
};

template <class Fn> static void succs(const Term &t, Fn fn) {
  if (t.k == T_JMP) fn(t.t);
  else if (t.k == T_BR) { fn(t.t); fn(t.f); }
  else if (t.k == T_TABLE) { set<int> s(t.tbl.begin(), t.tbl.end()); for (int x : s) fn(x); }
}
static bool leaf(const Ins &i) { return i.op == O_CONST || i.op == O_GADDR || i.op == O_FADDR; }

static thread_local std::unordered_map<string, vector<Solution>> cache;
static string keyof(const Problem &p, int beam, int k, Sym *scr) {
  string s; auto w = [&](long x) { s.append((char *)&x, sizeof x); };
  auto l = [&](const vector<int> &v) { w((long)v.size()); for (int x : v) w(x); };
  for (auto &v : p.v) { w(v.konst | v.virt << 1); w(v.cval); w((long)v.sym); w(v.homeaddr); w(v.homestore); w(v.homekill); w(v.base); w(v.off); }
  w(-7);
  for (auto &n : p.n) { w(n.op); l(n.a); w(n.res); w(n.res2); w((long)n.sym); w(n.nres); w(n.carry); w(n.vol | n.ramload << 1 | n.comm << 2); w(n.pred[0]); w(n.pred[1]); }
  l(p.D); l(p.R); w(p.Aval); w(p.gk); w(p.cond); l(p.need); l(p.gD); l(p.gR); w(p.gA); w(p.jna); w(p.maxd); w(p.maxr); l(p.mustR); w(beam); w(k); w((long)scr);
  return s;
}
static thread_local Sym *scratch;             // memory for blocks that need it (null: recursive function)
static vector<Solution> solvec(const Problem &p, int beam, int k) {
  string key = keyof(p, beam, k, scratch);
  auto it = cache.find(key); if (it != cache.end()) return it->second;
  auto r = solve(p, beam, k);
  if (r.empty()) r = solve(p, beam * 3, k, true);
  if (r.empty() && getenv("MISER16DBG")) fprintf(stderr, "naive: gk %d nodes %zu D %zu R %zu\n", p.gk, p.n.size(), p.D.size(), p.R.size());
  if (r.empty() && scratch) { Solution q = naive(p, scratch); if (q.ok) r.push_back(q); }
  if (getenv("MISER16DBG") && r.size() == 1 && r[0].code.size() > 0 && r[0].maxd == 0 && p.n.size() < 20) {
    fprintf(stderr, "FAIL beam %d gk %d cond %d gA %d jna %d\n", beam, p.gk, p.cond, p.gA, p.jna);
    if (atoi(getenv("MISER16DBG")) > 1) { auto q = solve(p, 10000, 1); fprintf(stderr, "wide: %s cost %g\n", q.empty() ? "FAIL" : "ok", q.empty() ? 0. : q[0].cost); }
    for (size_t i = 0; i < p.v.size(); i++) fprintf(stderr, " v%zu%s%s c=%d sym=%s home=%d/%d/%d base=%d+%d\n", i, p.v[i].konst ? " K" : "", p.v[i].virt ? " virt" : "", p.v[i].cval, p.v[i].sym ? p.v[i].sym->name.c_str() : "-", p.v[i].homeaddr, p.v[i].homestore, p.v[i].homekill, p.v[i].base, p.v[i].off);
    for (size_t i = 0; i < p.n.size(); i++) { fprintf(stderr, " n%zu %s", i, opname[p.n[i].op]); for (int a : p.n[i].a) fprintf(stderr, " v%d", a); fprintf(stderr, " -> v%d v%d carry %d pred %llx %s\n", p.n[i].res, p.n[i].res2, p.n[i].carry, (long long)p.n[i].pred[0], p.n[i].sym ? p.n[i].sym->name.c_str() : ""); }
    auto l = [&](const char *n, const vector<int> &v) { fprintf(stderr, " %s:", n); for (int x : v) fprintf(stderr, " v%d", x); fprintf(stderr, "\n"); };
    l("D", p.D); l("R", p.R); l("need", p.need); l("gD", p.gD); l("gR", p.gR); l("mustR", p.mustR);
  }
  if (cache.size() > 200000) cache.clear();
  return cache[key] = r;
}

static Sym icallee; Sym *const ICALLEE = &icallee;

namespace {
struct CG {
  Func &f;
  vector<set<int>> livein;
  vector<vector<int>> users_blk;
  vector<int> web; vector<Sym *> webhome;
  vector<char> edge;
  map<int, int> loopof;              // for A: block -> header
  map<int, set<int>> loops;          // header -> body
  double freq(int b) const { return std::pow(8.0, std::min(5, f.b[b].depth)); }

  CG(Func &f) : f(f) {}

  vector<int> phis(int b) const { vector<int> r; for (int v : f.b[b].phis) if (f.v[v].op == O_PHI) r.push_back(v); return r; }
  int predidx(int s, int p) const { auto &pr = f.b[s].preds; return (int)(std::find(pr.begin(), pr.end(), p) - pr.begin()); }

  int thr = 44, cutat = 32;
  void split_long() {
    for (size_t b = 0; b < f.b.size(); b++) {
      if (f.b[b].dead || (int)f.b[b].ins.size() <= thr) continue;
      size_t cut = cutat; for (size_t i = 0; i < f.b[b].ins.size(); i++) if (f.v[f.b[b].ins[i]].op == O_PARAM) cut = std::max(cut, i + 1);
      // never between a carry producer and its consumer, or a call and its second result
      auto bad = [&](size_t c) { for (size_t i = c; i < f.b[b].ins.size(); i++) { const Ins &x = f.v[f.b[b].ins[i]]; int need = x.op == O_ADDC || x.op == O_SUBC ? x.a[2] : x.op == O_RES ? x.a[0] : -1; if (need >= 0) for (size_t j = 0; j < c; j++) if (f.b[b].ins[j] == need) return true; } return false; };
      while (cut < f.b[b].ins.size() && bad(cut)) cut++;
      if (cut >= f.b[b].ins.size()) continue;
      int n = (int)f.b.size(); f.b.emplace_back();
      Block &B = f.b[b], &N = f.b[n];
      N.ins.assign(B.ins.begin() + cut, B.ins.end()); B.ins.resize(cut);
      for (int v : N.ins) f.v[v].blk = n;
      N.term = B.term; N.depth = B.depth; B.term = Term(); B.term.k = T_JMP; B.term.t = n; N.preds = {(int)b};
      succs(N.term, [&](int s) { for (int &p : f.b[s].preds) if (p == (int)b) p = n; });
    }
  }
  void split_edges() {
    edge.assign(f.b.size(), 0);
    size_t n0 = f.b.size();
    for (size_t b = 0; b < n0; b++) {
      if (f.b[b].dead) continue;
      if (f.b[b].term.k != T_BR && f.b[b].term.k != T_TABLE) continue;
      set<int> ss; succs(f.b[b].term, [&](int s) { ss.insert(s); });
      for (int s : ss) if (f.b[s].preds.size() > 1) {
        int e = (int)f.b.size(); f.b.emplace_back(); edge.push_back(1);
        Term &t = f.b[b].term; if (t.t == s) t.t = e; if (t.f == s) t.f = e; for (int &x : t.tbl) if (x == s) x = e;
        f.b[e].term.k = T_JMP; f.b[e].term.t = s; f.b[e].preds = {(int)b}; f.b[e].depth = std::min(f.b[b].depth, f.b[s].depth);
        for (int &p : f.b[s].preds) if (p == (int)b) { p = e; break; }
      }
    }
  }
  void liveness() {
    livein.assign(f.b.size(), {}); bool ch = true;
    vector<set<int>> use(f.b.size()), def(f.b.size());
    for (size_t b = 0; b < f.b.size(); b++) {
      if (f.b[b].dead) continue;
      for (int v : phis((int)b)) def[b].insert(v);
      auto u = [&](int a) { if (!leaf(f.v[a]) && !def[b].count(a)) use[b].insert(a); };
      for (int v : f.b[b].ins) { for (int a : f.v[v].a) u(a); def[b].insert(v); }
      if (f.b[b].term.c >= 0) u(f.b[b].term.c);
      for (int x : f.b[b].term.vals) u(x);
    }
    while (ch) {
      ch = false;
      for (size_t b = f.b.size(); b-- > 0;) {
        if (f.b[b].dead) continue;
        set<int> in = use[b];
        succs(f.b[b].term, [&](int s) {
          for (int v : livein[s]) if (!def[b].count(v)) in.insert(v);
          int k = predidx(s, (int)b);
          for (int p : phis(s)) { int a = f.v[p].a[k]; if (!leaf(f.v[a]) && !def[b].count(a)) in.insert(a); }
        });
        if (in != livein[b]) { livein[b] = in; ch = true; }
      }
    }
  }
  // webs: phis with their arguments
  vector<char> homable;
  void webs() {
    int n = (int)f.v.size(); web.resize(n); for (int i = 0; i < n; i++) web[i] = i;
    // groups of values that are alive together at a block boundary cannot share a home
    vector<set<int>> grp(n); int ng = 0;
    auto group = [&](const set<int> &s) { for (int v : s) grp[v].insert(ng); ng++; };
    for (size_t b = 0; b < f.b.size(); b++) {
      if (f.b[b].dead) continue;
      set<int> in = livein[b]; for (int p : phis((int)b)) in.insert(p); group(in);
      set<int> out; succs(f.b[b].term, [&](int s) { out.insert(livein[s].begin(), livein[s].end()); int k = predidx(s, (int)b); for (int p : phis(s)) { int a = f.v[p].a[k]; if (!leaf(f.v[a])) out.insert(a); } });
      group(out);
    }
    std::function<int(int)> fd = [&](int x) { while (web[x] != x) x = web[x] = web[web[x]]; return x; };
    vector<std::tuple<double, int, int>> mv;
    for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead) for (int p : phis((int)b)) for (size_t k = 0; k < f.v[p].a.size(); k++) if (!leaf(f.v[f.v[p].a[k]])) mv.emplace_back(-freq(f.b[b].preds[k]), p, f.v[p].a[k]);
    std::sort(mv.begin(), mv.end());
    for (auto &m : mv) {
      int x = fd(std::get<1>(m)), y = fd(std::get<2>(m)); if (x == y) continue;
      bool clash = false; for (int g : grp[x]) if (grp[y].count(g)) { clash = true; break; }
      if (clash) continue;
      web[y] = x; grp[x].insert(grp[y].begin(), grp[y].end());
    }
    for (int i = 0; i < n; i++) web[i] = fd(i);
    homable.assign(n, 1); webhome.assign(n, nullptr);
  }
  bool homed(const Config &c, int v) const { return !leaf(f.v[v]) && c.home.count(web[v]); }
  Sym *homesym(int v) { Sym *&s = webhome[web[v]]; if (!s) { s = M.fresh(f.name + ".v" + std::to_string(web[v])); s->owner = &f; s->size = 1; s->defined = true; } return s; }

  // ---- block problem ----
  struct Ctx { Problem p; map<int, int> id; map<std::tuple<int, int, Sym *>, int> kid; map<pair<int, long>, int> bases; };
  int baseid(Ctx &c, int kind, long x) { auto k = std::make_pair(kind, x); auto it = c.bases.find(k); if (it != c.bases.end()) return it->second; int n = (int)c.bases.size(); return c.bases[k] = std::min(n, 250); }
  int kval(Ctx &c, Op op, int imm, Sym *s) {
    imm = s ? imm : imm & 0xffff;
    auto k = std::make_tuple((int)op, imm, s); auto it = c.kid.find(k); if (it != c.kid.end()) return it->second;
    SVal v; v.konst = true; v.cval = imm; v.sym = s; v.words = s ? 1 : litwords(imm);
    if (op == O_GADDR) { v.base = baseid(c, 1, (long)s); v.off = sx16(imm); } else if (op == O_CONST) { v.base = baseid(c, 2, 0); v.off = sx16(imm); } else v.base = baseid(c, 3, (long)s);
    c.p.v.push_back(v); return c.kid[k] = (int)c.p.v.size() - 1;
  }
  int val(Ctx &c, int v) {
    if (v < 0) { auto it = c.id.find(v); if (it != c.id.end()) return it->second; SVal x; x.base = baseid(c, 4, v); c.p.v.push_back(x); return c.id[v] = (int)c.p.v.size() - 1; }
    const Ins &i = f.v[v];
    if (leaf(i)) return kval(c, i.op, i.imm, i.sym);
    auto it = c.id.find(v); if (it != c.id.end()) return it->second;
    SVal x; int bv = v, off = 0;
    while (f.v[bv].op == O_ADD && f.v[f.v[bv].a[1]].op == O_CONST) { off += sx16(f.v[f.v[bv].a[1]].imm); bv = f.v[bv].a[0]; }
    x.base = baseid(c, 0, bv); x.off = off;
    c.p.v.push_back(x); return c.id[v] = (int)c.p.v.size() - 1;
  }
  bool alias(int p, int q) {
    auto dec = [&](int v) { int off = 0; while (f.v[v].op == O_ADD && f.v[f.v[v].a[1]].op == O_CONST) { off += sx16(f.v[f.v[v].a[1]].imm); v = f.v[v].a[0]; } return std::make_pair(v, off); };
    auto a = dec(p), b = dec(q); const Ins &x = f.v[a.first], &y = f.v[b.first];
    if (x.op == O_GADDR && y.op == O_GADDR) return x.sym == y.sym && sx16(x.imm + a.second) == sx16(y.imm + b.second);
    if (a.first == b.first) return ((a.second - b.second) & 0xffff) == 0;
    if (x.op == O_CONST && y.op == O_CONST) return ((x.imm + a.second - y.imm - b.second) & 0xffff) == 0;
    if ((x.op == O_CONST && y.op == O_GADDR && x.imm >= 0x8000 && !a.second) || (y.op == O_CONST && x.op == O_GADDR && y.imm >= 0x8000 && !b.second)) return false;
    return true;
  }
  int aphiOf(const Config &cfg, int b) const { for (auto &l : cfg.aphi) { auto it = loops.find(l.first); if (it != loops.end() && it->second.count(b)) return l.second; } return -1; }

  Ctx base(const Config &cfg, int b, const Lay &in) {
    Ctx c; Problem &p = c.p; p.maxd = f.capd; p.maxr = f.capr;
    int ap = aphiOf(cfg, b), an = -1;
    if (ap >= 0) { int v = val(c, ap); p.v[v].virt = true; an = apnext.at(ap); }
    for (int v : in.D) { int x = val(c, v); p.D.push_back(x); }
    for (int v : in.R) { int x = val(c, v); p.R.push_back(x); }
    if (in.A >= 0) { int x = val(c, in.A); p.Aval = x; }
    if (an >= 0) { int x = val(c, an); p.v[x].virt = true; }
    // homes that hold something on entry
    for (int v : livein[b]) if (homed(cfg, v)) { int h = kval(c, O_GADDR, 0, homesym(v)); int x = val(c, v); p.v[x].homeaddr = h; }
    for (int v : phis(b)) if (homed(cfg, v)) { int h = kval(c, O_GADDR, 0, homesym(v)); int x = val(c, v); p.v[x].homeaddr = h; }
    vector<pair<int, int>> effects;  // (instruction, node)
    map<int, int> nodeof;
    int tailn = tailcall(b);
    for (int v : f.b[b].ins) {
      const Ins &i = f.v[v];
      if (i.op == O_PARAM || i.op == O_NOP || v == tailn) continue;
      if (v == an) continue;
      if (i.op == O_RES) { int x = val(c, v); if (i.a[0] != tailn) { p.n[nodeof[i.a[0]]].res2 = x; } continue; }
      SNode n; n.op = i.op; for (int a : i.a) n.a.push_back(val(c, a));
      if (i.op == O_ADDC || i.op == O_SUBC) {
        n.carry = nodeof.at(i.a[2]);
        n.a.pop_back();
        // x -c y computes x + ~y + carry. Complement a constant and
        // swap the operation when this shortens the literal. Both the
        // result and outgoing carry are identical, including wraparound.
        const SVal &rhs = p.v[n.a[1]];
        if (rhs.konst && !rhs.sym && litwords(~rhs.cval) < rhs.words) {
          n.op = i.op == O_ADDC ? O_SUBC : O_ADDC;
          n.a[1] = kval(c, O_CONST, ~rhs.cval, nullptr);
        }
      }
      if (i.op != O_STORE) n.res = val(c, v);
      if (i.op == O_CALL || i.op == O_ICALL) { n.sym = i.sym; n.nres = i.imm; if (!i.imm) n.res = -1; if (i.op == O_ICALL) n.sym = ICALLEE; }
      n.vol = i.vol;
      n.comm = n.op == O_ADD || n.op == O_ADDC || n.op == O_AND || n.op == O_OR ||
               n.op == O_XOR || n.op == O_MULLO || n.op == O_MULHI ||
               (n.op == O_CALL && i.sym->lib && i.a.size() == 2 &&
                (i.sym->name == "__mul" || i.sym->name == "__umul32" || i.sym->name == "__smul32"));
      if (i.op == O_LOAD) { const SVal &a = p.v[n.a[0]]; n.ramload = !i.vol && !(a.konst && !a.sym && a.cval >= 0x8000); }
      int id = (int)p.n.size(); nodeof[v] = id;
      bool eff = i.op == O_LOAD || i.op == O_STORE || ((i.op == O_CALL && !i.pure) || i.op == O_ICALL);
      if (eff) {
        for (auto &e : effects) {
          const Ins &j = f.v[e.first]; bool dep = false;
          bool ci = i.op == O_CALL || i.op == O_ICALL, cj = j.op == O_CALL || j.op == O_ICALL;
          if (ci || cj) dep = true;
          else if (i.vol && j.vol) dep = true;
          else if (i.op == O_STORE || j.op == O_STORE) dep = alias(i.a[0], j.a[0]);
          if (dep) n.pred[e.second >> 6] |= 1ull << (e.second & 63);
        }
        effects.push_back({v, id});
      }
      p.n.push_back(n);
    }
    // the operands of the second half of a carry pair must exist before the first half runs
    for (auto &n : p.n) if (n.carry >= 0) for (int a : n.a) for (size_t j = 0; j < p.n.size(); j++) if ((p.n[j].res == a || p.n[j].res2 == a) && (int)j != n.carry) p.n[n.carry].pred[j >> 6] |= 1ull << (j & 63);
    return c;
  }
  // store v into the home of web(w)
  void homestore(Ctx &c, const Config &, int v, int w, int oldv) {
    Problem &p = c.p; int h = kval(c, O_GADDR, 0, homesym(w)); int x = val(c, v);
    SNode n; n.op = O_STORE; n.a = {h, x};
    int id = (int)p.n.size(); p.n.push_back(n);
    if (oldv >= 0) p.v[val(c, oldv)].homekill = id;
    if (!p.v[x].konst && homed_v(v, w)) { p.v[x].homeaddr = h; p.v[x].homestore = id; }
  }
  bool homed_v(int v, int w) const { return !leaf(f.v[v]) && web[v] == web[w]; }
  int entryhome(const Config &cfg, int b, int w) { for (int v : livein[b]) if (homed(cfg, v) && web[v] == w) return v; for (int v : phis(b)) if (homed(cfg, v) && web[v] == w) return v; return -1; }

  // the stores to homes that leaving b requires (toS: only for this successor, -1: all)
  void homestores(Ctx &c, const Config &cfg, int b) {
    map<int, int> want;     // web -> value
    succs(f.b[b].term, [&](int s) {
      for (int v : livein[s]) if (homed(cfg, v)) want[web[v]] = v;
      if (f.b[b].term.k == T_JMP) { int k = predidx(s, b); for (int p : phis(s)) if (homed(cfg, p)) want[web[p]] = f.v[p].a[k]; }
    });
    for (auto &w : want) {
      int have = entryhome(cfg, b, w.first);
      if (have == w.second) continue;
      int rep = -1; for (size_t v = 0; v < f.v.size(); v++) if (web[v] == w.first) { rep = (int)v; break; }
      homestore(c, cfg, w.second, rep, have);
    }
  }
  // what must be on the stacks when s starts, seen from its predecessor b
  vector<int> needs(const Config &cfg, int s, int b, vector<int> *names = nullptr) {
    vector<int> r; int ap = aphiOf(cfg, s), an = ap >= 0 ? apnext.at(ap) : -1;
    for (int v : livein[s]) if (!homed(cfg, v) && v != ap && v != an) { r.push_back(v); if (names) names->push_back(v); }
    int k = predidx(s, b);
    for (int p : phis(s)) if (!homed(cfg, p) && p != ap) { r.push_back(f.v[p].a[k]); if (names) names->push_back(p); }
    return r;
  }
  // which pointer value A must hold on entry to s, seen from b (-1: none)
  int needA(const Config &cfg, int s, int b, int *name = nullptr) {
    int ap = aphiOf(cfg, s); if (ap < 0) return -1;
    if (f.v[ap].blk == s) { if (name) *name = ap; return f.v[ap].a[predidx(s, b)]; }
    int an = apnext.at(ap); int r = livein[s].count(ap) ? ap : livein[s].count(an) ? an : ap;
    if (name) *name = r; return r;
  }
  map<int, int> apnext;            // A phi -> its increment

  int tailcall(int b) {
    if (f.b[b].term.k != T_RET || noTail) return -1;
    const auto &ins = f.b[b].ins; if (ins.empty()) return -1;
    int last = -1; for (size_t k = ins.size(); k-- > 0;) if (f.v[ins[k]].op != O_RES) { last = ins[k]; break; }
    if (last < 0) return -1; const Ins &c = f.v[last];
    if (c.op != O_CALL) return -1;
    const auto &r = f.b[b].term.vals;
    if ((int)r.size() != c.imm) return -1;
    if (r.size() > 0 && r[0] != last) return -1;
    if (r.size() > 1 && !(f.v[r[1]].op == O_RES && f.v[r[1]].a[0] == last)) return -1;
    return last;
  }
  bool noTail = false;

  struct Best { bool ok = false, inv = false, jna = false; int jt = -1, jf = -1; double cost = 1e18; Solution sol; set<int> elide; map<int, Lay> lays; };

  // exact goal from the layout of s as seen from b
  bool exact(Ctx &c, const Lay &L, int s, int b) {
    int k = predidx(s, b);
    auto m = [&](int v) { if (v >= 0 && f.v[v].op == O_PHI && f.v[v].blk == s) return f.v[v].a[k]; return v; };
    c.p.gk = G_EXACT; c.p.gD.clear(); c.p.gR.clear();
    for (int v : L.D) c.p.gD.push_back(val(c, m(v)));
    for (int v : L.R) c.p.gR.push_back(val(c, m(v)));
    return true;
  }
  int back(Ctx &c, int pid) { for (auto &x : c.id) if (x.second == pid) return x.first; return 1 << 30; }
  // turn a final state into the layout of successor s (names for phis)
  Lay translate(Ctx &c, const Solution &sol, const Config &cfg, int s, int b, bool clean) {
    Lay L; L.set = true;
    vector<int> names, vals = needs(cfg, s, b, &names); vector<char> used(vals.size(), 0);
    int junk = -2;
    auto conv = [&](int pid) {
      for (size_t i = 0; i < vals.size(); i++) if (!used[i] && val(c, vals[i]) == pid) { used[i] = 1; return names[i]; }
      return junk--;
    };
    (void)clean;
    // the copy nearest to the top is the useful one
    vector<int> D(sol.D.size()), R(sol.R.size());
    for (size_t i = sol.D.size(); i-- > 0;) D[i] = conv(sol.D[i]);
    for (size_t i = sol.R.size(); i-- > 0;) R[i] = conv(sol.R[i]);
    L.D = D; L.R = R; int nm = -1; if (needA(cfg, s, b, &nm) >= 0) L.A = nm;
    return L;
  }

  void setA(Ctx &c, const Config &cfg, int s, int b) { int a = needA(cfg, s, b); if (a >= 0) c.p.gA = val(c, a); }

  double limit = 1e30;
  vector<Lay> lastlay;
  bool fits(const Config &cfg, int s, const Lay &L) {
    if (f.b[s].preds.empty()) return false; vector<int> n; needs(cfg, s, f.b[s].preds[0], &n); vector<int> l = L.D; l.insert(l.end(), L.R.begin(), L.R.end()); std::sort(n.begin(), n.end()); std::sort(l.begin(), l.end()); if (n != l) return false;
    int nm = -1; needA(cfg, s, f.b[s].preds[0], &nm); return nm == L.A;
  }
  CFunc run(const Config &cfg0) {
    Config cfg = cfg0; for (auto it = cfg.force.begin(); it != cfg.force.end();) if (fits(cfg, it->first, it->second)) ++it; else it = cfg.force.erase(it);
    CFunc out; out.f = &f; out.ok = false;
    int nb = (int)f.b.size();
    vector<Lay> lay(nb); vector<char> placed(nb, 0), elided(nb, 0);
    // parameters arrive on the data stack, the last one on top
    lay[0].set = true; lay[0].D.assign(f.nparam, 0); for (int i = 0; i < f.nparam; i++) lay[0].D[i] = -1000001 - i;
    for (int v : f.b[0].ins) if (f.v[v].op == O_PARAM) lay[0].D[f.v[v].imm] = v;
    double words = 0, cyc = 0;
    vector<int> st{0};
    auto resolve = [&](int s) { while (s >= 0 && elided[s]) s = f.b[s].term.t; return s; };
    auto place = [&](int b, const vector<MI> &code) { CBlock cb; cb.id = b; cb.code = code; cb.depth = f.b[b].depth; out.b.push_back(cb); int w = codewords(code); words += w; cyc += freq(b) * w; };
    while (!st.empty()) {
      int b = st.back(); st.pop_back();
      if (placed[b] || elided[b]) continue;
      while (b >= 0) {
        placed[b] = 1;
        const Term &t = f.b[b].term; int next = -1;
        if (!lay[b].set) { fprintf(stderr, "internal: block b%d of %s has no layout\n", b, f.name.c_str()); return out; }
        const Best &r = step(b, cfg, lay, placed, elided);
        if (!r.ok) return out;
        for (int e : r.elide) elided[e] = 1;
        for (auto &l : r.lays) lay[l.first] = l.second;
        place(b, r.sol.code); if (words + f.lambda * cyc > limit) return out;
        CBlock &cb = out.b.back();
        if (t.k == T_RET) {
          int tc = tailcall(b);
          if (tc >= 0) { words++; cyc += freq(b); }
        } else if (t.k == T_JMP) {
          int s = t.t; cb.end = E_JMP; cb.t = s;
          if (!placed[s]) next = s; else { words++; cyc += freq(b); }
        } else if (t.k == T_BR) {
          int T = resolve(t.t), F = resolve(t.f);
          cb.end = r.jna ? E_JNA : E_JZ;
          if (r.jna) { cb.t = resolve(r.jt); cb.f = resolve(r.jf); }
          else { cb.t = r.inv ? T : F; cb.f = r.inv ? F : T; }
          words++; cyc += freq(b);
          int other = cb.t, fall = cb.f;
          if (!placed[other] && !elided[other]) st.push_back(other);
          if (!placed[fall]) next = fall; else { words++; cyc += freq(b); }
        } else {
          cb.end = E_TABLE; cb.tbl = t.tbl;
          words += 5 + t.tbl.size(); cyc += freq(b) * 6;
          set<int> ss(t.tbl.begin(), t.tbl.end());
          for (int s : ss) if (!placed[s]) st.push_back(s);
        }
        b = next;
      }
    }
    // a non-elided edge block that is only a jump is folded by the linker
    out.cost = words + f.lambda * cyc; out.words = (int)words; out.ok = true; lastlay = lay;
    return out;
  }
  // Everything that decides the code of one block, so that a change elsewhere does not solve it again.
  std::unordered_map<string, Best> steps; vector<vector<int>> rel;
  void relevant() {
    rel.assign(f.b.size(), {});
    for (size_t b = 0; b < f.b.size(); b++) {
      if (f.b[b].dead) continue;
      set<int> w; auto add = [&](int s) { for (int v : livein[s]) w.insert(web[v]); for (int p : phis(s)) { w.insert(web[p]); for (int a : f.v[p].a) if (!leaf(f.v[a])) w.insert(web[a]); } };
      add((int)b); succs(f.b[b].term, [&](int s) { add(s); if (edge[s]) add(f.b[s].term.t); });
      for (int v : f.b[b].ins) w.insert(web[v]);
      rel[b].assign(w.begin(), w.end());
    }
  }
  const Best &step(int b, const Config &cfg, const vector<Lay> &lay, const vector<char> &placed, const vector<char> &elided) {
    string key; auto w = [&](int x) { key.append((const char *)&x, sizeof x); };
    auto pl = [&](const Lay &l) { if (!l.set) { w(-1); return; } w((int)l.D.size()); for (int v : l.D) w(v); w((int)l.R.size()); for (int v : l.R) w(v); w(l.A); };
    w(b); w(cfg.beam); pl(lay[b]); u32 m = 0; int k = 0;
    for (int x : rel[b]) { m |= (u32)cfg.home.count(x) << k; if (++k == 32) { w((int)m); m = 0; k = 0; } } w((int)m);
    for (auto &a : cfg.aphi) { w(a.first); w(a.second); }
    auto tg = [&](int s) { w(placed[s]); pl(lay[s]); if (cfg.force.count(s)) pl(cfg.force.at(s)); };
    succs(f.b[b].term, [&](int s) { tg(s); if (edge[s]) tg(f.b[s].term.t); });
    auto it = steps.find(key); if (it != steps.end()) return it->second;
    if (steps.size() > 100000) steps.clear();
    Best &r = steps[key]; r = dostep(b, cfg, lay, placed, elided); return r;
  }
  Best dostep(int b, const Config &cfg, const vector<Lay> &lay, const vector<char> &placed, const vector<char> &elided) {
    const Term &t = f.b[b].term; Best r;
    Ctx c = base(cfg, b, lay[b]); homestores(c, cfg, b);
    if (t.k == T_BR) { tryBranch(b, c, cfg, lay, placed, elided, r); return r; }
    int tc = -1;
    if (t.k == T_RET) {
      tc = tailcall(b);
      if (tc >= 0) { c.p.gk = G_TAIL; for (int a : f.v[tc].a) c.p.gD.push_back(val(c, a)); }
      else { c.p.gk = G_RET; for (int v : t.vals) c.p.gD.push_back(val(c, v)); }
    } else if (t.k == T_JMP) {
      int s = t.t; setA(c, cfg, s, b);
      const Lay *L = lay[s].set ? &lay[s] : cfg.force.count(s) ? &cfg.force.at(s) : nullptr;
      if (L) { exact(c, *L, s, b); if (!lay[s].set) r.lays[s] = *L; }
      else { c.p.gk = f.b[s].preds.size() == 1 ? G_FREE : G_CLEAN; for (int v : needs(cfg, s, b)) c.p.need.push_back(val(c, v)); mustR(c, cfg, s, b); }
    } else if (t.k == T_TABLE) {
      c.p.gk = G_FREE; c.p.cond = val(c, t.c); set<int> nn; set<int> ss(t.tbl.begin(), t.tbl.end());
      for (int s : ss) { for (int v : needs(cfg, s, b)) nn.insert(val(c, v)); setA(c, cfg, s, b); }
      c.p.need.assign(nn.begin(), nn.end());
    } else return r;
    auto sv = solvec(c.p, cfg.beam, 1); if (sv.empty()) return r;
    r.ok = true; r.sol = sv[0];
    if (tc >= 0) { MI m{MI_JSYM}; m.sym = f.v[tc].sym; m.enc = (u16)(f.v[tc].a.size() << 8 | f.v[tc].imm); r.sol.code.push_back(m); }
    if (t.k == T_JMP && c.p.gk != G_EXACT) r.lays[t.t] = translate(c, r.sol, cfg, t.t, b, c.p.gk == G_CLEAN);
    if (t.k == T_TABLE) { set<int> ss(t.tbl.begin(), t.tbl.end()); for (int s : ss) r.lays[s] = translate(c, r.sol, cfg, s, b, false); }
    return r;
  }
  static int codewords(const vector<MI> &c) { int n = 0; for (auto &m : c) n += m.k == MI_JSYM ? 0 : m.k == MI_LIT && !m.sym ? litwords(m.val) : 1; return n; }
  void mustR(Ctx &c, const Config &cfg, int s, int b) {      // an A loop that ends with jna wants its limit in R
    auto it = cfg.aphi.find(s); if (it == cfg.aphi.end()) return;
    int e = aend.count(it->second) ? aend.at(it->second) : -1; if (e < 0) return;
    (void)b; c.p.mustR = {val(c, e)};
    if (leaf(f.v[e])) c.p.need.push_back(val(c, e));
  }
  map<int, int> aend;              // A phi -> limit it is compared with

  void tryBranch(int b, const Ctx &c0, const Config &cfg, const vector<Lay> &lay, const vector<char> &placed, const vector<char> &, Best &best) {
    const Term &t = f.b[b].term;
    int E[2] = {t.t, t.f};
    bool ed[2] = {(bool)edge[E[0]], (bool)edge[E[1]]};
    int tgt[2]; for (int i = 0; i < 2; i++) tgt[i] = ed[i] ? f.b[E[i]].term.t : E[i];
    // can edge i vanish: no store to a home on it
    auto canelide = [&](int i) {
      if (!ed[i]) return false;
      int s = tgt[i], k = predidx(s, E[i]);
      for (int p : phis(s)) if (homed(cfg, p)) { int a = f.v[p].a[k]; if (leaf(f.v[a]) || web[a] != web[p]) return false; }
      return true;
    };
    double fr = freq(b);
    for (int mask = 0; mask < 4; mask++) {
      if ((mask & 1) && !canelide(0)) continue;
      if ((mask & 2) && !canelide(1)) continue;
      if (tgt[0] == tgt[1] && mask == 3) { }
      Ctx c = c0; Problem &p = c.p;
      // goal
      bool isexact = false, clean = false; int setter = -1; bool bad = false; double extra = 0;
      vector<Lay> tl(2);
      for (int i = 0; i < 2 && !bad; i++) if (mask >> i & 1) {
        int s = tgt[i]; Lay L = lay[s]; if (!L.set && cfg.force.count(s)) L = cfg.force.at(s);
        if (L.set) {
          Ctx d = c; exact(d, L, s, E[i]);
          if (isexact) { if (d.p.gD != c.p.gD || d.p.gR != c.p.gR) bad = true; }
          else if (clean) bad = true;
          else { c = d; isexact = true; }
          tl[i] = L;
        } else {
          if (isexact || clean) { bad = true; break; }
          clean = true; setter = i;
        }
      }
      if (bad) continue;
      vector<int> nd[2]; for (int i = 0; i < 2; i++) { if (mask >> i & 1) nd[i] = needs(cfg, tgt[i], E[i]); else nd[i] = needsE(cfg, E[i], b); }
      if (isexact) {
        set<int> have(c.p.gD.begin(), c.p.gD.end()); have.insert(c.p.gR.begin(), c.p.gR.end());
        for (int i = 0; i < 2; i++) for (int v : nd[i]) { int x = val(c, v); if (!c.p.v[x].konst && !have.count(x)) bad = true; }
      } else if (clean) {
        c.p.gk = G_CLEAN; for (int v : nd[setter]) c.p.need.push_back(val(c, v)); mustR(c, cfg, tgt[setter], E[setter]);
        set<int> have(c.p.need.begin(), c.p.need.end());
        for (int v : nd[1 - setter]) { int x = val(c, v); if (!c.p.v[x].konst && !have.count(x)) bad = true; }
      } else {
        c.p.gk = G_FREE; set<int> nn; for (int i = 0; i < 2; i++) for (int v : nd[i]) { int x = val(c, v); if (!c.p.v[x].konst) nn.insert(x); }
        c.p.need.assign(nn.begin(), nn.end());
      }
      if (bad) continue;
      // A across the branch
      int an[2]; bool abad = false; int want = -1;
      for (int i = 0; i < 2; i++) { an[i] = (mask >> i & 1) ? needA(cfg, tgt[i], E[i]) : needA(cfg, E[i], b); if (an[i] >= 0) { int x = val(c, an[i]); if (want >= 0 && want != x) abad = true; want = x; } }
      if (abad) continue; if (want >= 0) c.p.gA = want;
      // polarity: which side can follow directly
      int go[2]; for (int i = 0; i < 2; i++) go[i] = (mask >> i & 1) ? tgt[i] : E[i];
      for (int i = 0; i < 2; i++) if (!(mask >> i & 1) && ed[i]) extra += 1 + f.lambda * freq(E[i]) + 0.3;   // the edge block ends with a jump, and holds the shuffle
      bool pt = placed[go[0]], pf = placed[go[1]];
      for (int inv = 0; inv < 2; inv++) {
        if (inv && !(pt || !pf)) continue;
        if (inv && !pt && f.opt < 2 && 1) { if (!pt) continue; }
        Ctx d = c; Problem &q = d.p; int cv = t.c; int cid = val(d, cv);
        // jna: the condition is pointer != limit
        if (inv) {
          SNode n; n.op = O_EQZ; n.a = {cid}; SVal x; x.base = baseid(d, 5, 0); q.v.push_back(x); n.res = (int)q.v.size() - 1; q.n.push_back(n); cid = n.res;
        }
        q.cond = cid;
        auto sv = solvec(q, cfg.beam, 1);
        if (!sv.empty()) {
          double w = codewords(sv[0].code) + 1 + (sv[0].cost - codewords(sv[0].code)); bool fallplaced = inv ? pf : pt; if (fallplaced) w += 1;
          double cost = w * (1 + f.lambda * fr) + extra;
          if (cost < best.cost) {
            best.ok = true; best.cost = cost; best.sol = sv[0]; best.inv = inv; best.jna = false; best.elide.clear(); best.lays.clear();
            finish(best, d, cfg, b, mask, clean, setter, tgt, E, sv[0]);
          }
        }
      }
      // A loop closed by jna
      int ap = aphiOf(cfg, b);
      if (ap >= 0 && aend.count(ap) && aend.at(ap) >= 0 && jnacond.count(b)) {
        int side = jnacond.at(b);              // successor index taken while pointer != limit
        Ctx d = c; Problem &q = d.p; int e = aend.at(ap); int eid = val(d, e);
        // drop the comparison itself
        int cid = val(d, t.c); for (size_t k = 0; k < q.n.size(); k++) if (q.n[k].res == cid) {
          if (k + 1 != q.n.size()) { std::swap(q.n[k], q.n.back()); size_t L = q.n.size() - 1; for (auto &n : q.n) for (int w = 0; w < 1; w++) { bool x = n.pred[k >> 6] >> (k & 63) & 1, y = n.pred[L >> 6] >> (L & 63) & 1; n.pred[k >> 6] = (n.pred[k >> 6] & ~(1ull << (k & 63))) | (u64)y << (k & 63); n.pred[L >> 6] = (n.pred[L >> 6] & ~(1ull << (L & 63))) | (u64)x << (L & 63); if (n.carry == (int)L) n.carry = (int)k; } for (auto &v : q.v) { if (v.homestore == (int)L) v.homestore = (int)k; if (v.homekill == (int)L) v.homekill = (int)k; } }
          q.n.pop_back(); break; }
        q.jna = true; q.gA = val(d, apnext.at(ap));
        bool rok = false;
        if (q.gk == G_EXACT) rok = !q.gR.empty() && q.gR.back() == eid;
        else if (q.gk == G_FREE || q.gk == G_CLEAN) rok = false;
        if (rok) {
          auto sv = solvec(q, cfg.beam, 1);
          if (!sv.empty()) {
            double w = codewords(sv[0].code) + 1; bool fp = placed[go[1 - side]]; if (fp) w += 1;
            double cost = w * (1 + f.lambda * fr) + extra;
            if (cost < best.cost) {
              best.ok = true; best.cost = cost; best.sol = sv[0]; best.jna = true; best.jt = go[side]; best.jf = go[1 - side]; best.elide.clear(); best.lays.clear();
              finish(best, d, cfg, b, mask, clean, setter, tgt, E, sv[0]);
            }
          }
        }
      }
    }
  }
  map<int, int> jnacond;
  vector<int> needsE(const Config &cfg, int s, int b) { return needs(cfg, s, b); }
  void finish(Best &best, Ctx &c, const Config &cfg, int b, int mask, bool clean, int setter, int *tgt, int *E, const Solution &sol) {
    for (int i = 0; i < 2; i++) {
      if (mask >> i & 1) { best.elide.insert(E[i]); if (clean && setter == i) best.lays[tgt[i]] = translate(c, sol, cfg, tgt[i], E[i], true); else if (cfg.force.count(tgt[i])) best.lays[tgt[i]] = cfg.force.at(tgt[i]); }
      else best.lays[E[i]] = translate(c, sol, cfg, E[i], b, false);
    }
  }

  void findloops() {
    int n = (int)f.b.size(); vector<int> order, idx(n, -1); vector<char> seen(n, 0);
    std::function<void(int)> go = [&](int b) { seen[b] = 1; succs(f.b[b].term, [&](int s) { if (!seen[s]) go(s); }); order.push_back(b); };
    go(0); std::reverse(order.begin(), order.end());
    for (size_t i = 0; i < order.size(); i++) idx[order[i]] = (int)i;
    vector<int> dom(n, -1); dom[0] = 0; bool ch = true;
    while (ch) { ch = false; for (int b : order) { if (!b) continue; int d = -1; for (int p : f.b[b].preds) if (idx[p] >= 0 && dom[p] >= 0) { if (d < 0) d = p; else { int x = d, y = p; while (x != y) { while (idx[x] > idx[y]) x = dom[x]; while (idx[y] > idx[x]) y = dom[y]; } d = x; } } if (d != dom[b]) { dom[b] = d; ch = true; } } }
    loops.clear();
    for (int b : order) succs(f.b[b].term, [&](int h) {
      int x = b; while (x != h && x) x = dom[x]; if (x != h) return;
      set<int> &L = loops[h]; L.insert(h); vector<int> st; if (L.insert(b).second) st.push_back(b);
      while (!st.empty()) { int q = st.back(); st.pop_back(); for (int p : f.b[q].preds) if (idx[p] >= 0 && L.insert(p).second) st.push_back(p); }
    });
  }
  // pointers that can live in A: stepped by one, used only as load addresses and in the loop test
  vector<pair<int, int>> aphis;     // (header, phi)
  void findA() {
    if (!O.has_a) return;
    for (auto &l : loops) {
      int h = l.first; bool ok = true;
      for (int b : l.second) for (int v : f.b[b].ins) if (f.v[v].op == O_CALL || f.v[v].op == O_ICALL) ok = false;
      if (!ok) continue;
      for (int p : phis(h)) {
        int nx = -1; bool good = true; int nload = 0;
        for (size_t k = 0; k < f.v[p].a.size(); k++) if (l.second.count(f.b[h].preds[k])) { int a = f.v[p].a[k]; if (nx >= 0 && nx != a) good = false; nx = a; }
        if (!good || nx < 0 || f.v[nx].op != O_ADD || f.v[nx].a[0] != p || f.v[f.v[nx].a[1]].op != O_CONST || f.v[f.v[nx].a[1]].imm != 1) continue;
        int limit = -1, cmpb = -1, side = 0;
        for (size_t b = 0; b < f.b.size() && good; b++) {
          if (f.b[b].dead) continue;
          for (int v : f.b[b].ins) {
            const Ins &i = f.v[v]; if (i.op == O_NOP) continue;
            for (size_t k = 0; k < i.a.size(); k++) if (i.a[k] == p || i.a[k] == nx) {
              if (v == nx) continue;
              if (!l.second.count((int)b)) { good = false; break; }
              if (i.op == O_LOAD && !i.vol) { nload++; continue; }
              if (i.op == O_XOR && i.a[k] == nx && f.b[b].term.k == T_BR && f.b[b].term.c == v && limit < 0) { limit = i.a[1 - k]; cmpb = (int)b; continue; }
              good = false;
            }
          }
          if (f.b[b].term.c == p || f.b[b].term.c == nx) good = false;
          for (int x : f.b[b].term.vals) if (x == p || x == nx) good = false;
          for (int q : phis((int)b)) if (q != p) for (int a : f.v[q].a) if (a == p || a == nx) good = false;
          // both alive at a block boundary cannot be expressed
          if (livein[b].count(p) && livein[b].count(nx)) good = false;
          if (!l.second.count((int)b) && (livein[b].count(p) || livein[b].count(nx))) good = false;
        }
        // an address p + k with k != 0 that is computed as a value
        if (!good || !nload) continue;
        if (limit >= 0) {
          // the comparison must close the loop, and its limit must not change in it
          int blk = leaf(f.v[limit]) ? -1 : f.v[limit].blk; if (blk >= 0 && l.second.count(blk)) continue;
          const Term &t = f.b[cmpb].term; int T = edge[t.t] ? f.b[t.t].term.t : t.t; int F = edge[t.f] ? f.b[t.f].term.t : t.f;
          if (T == h) side = 0; else if (F == h) continue; else continue;
          jnacond[cmpb] = side; aend[p] = limit;
        }
        apnext[p] = nx; aphis.push_back({h, p});
      }
    }
  }
};
} // namespace

static void verify(Func &f, CFunc &c);

static CFunc codegen1(Func &f, int thr, int cut, double *probe);
// Every use of a carry gets its own addition, in the same block and with nothing in between that waits for its result.
static void fixcarry(Func &f) {
  set<int> taken;
  for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead) for (size_t k = 0; k < f.b[b].ins.size(); k++) {
    int v = f.b[b].ins[k]; if (f.v[v].op != O_ADDC && f.v[v].op != O_SUBC) continue; int c = f.v[v].a[2]; bool ok = f.v[c].blk == (int)b && !taken.count(c);
    if (ok) { set<int> seen; vector<int> st{f.v[v].a[0], f.v[v].a[1]}; while (!st.empty() && ok) { int x = st.back(); st.pop_back(); if (f.v[x].blk != (int)b || f.v[x].op == O_PHI || !seen.insert(x).second) continue; if (x == c) ok = false; for (int a : f.v[x].a) st.push_back(a); } }
    if (!ok) { Ins i = f.v[c]; i.blk = (int)b; f.v.push_back(i); int n = (int)f.v.size() - 1; f.v[v].a[2] = n; f.b[b].ins.insert(f.b[b].ins.begin() + k, n); k++; c = n; }
    taken.insert(c);
  }
}
CFunc codegen(Func &f) {
  static const int lv[][2] = {{44, 32}, {20, 14}, {10, 7}};
  fixcarry(f); size_t big = 0; for (auto &b : f.b) if (!b.dead) big = std::max(big, b.ins.size());
  Func save = f; int bk = 0; double bc = 1e30;
  if (big > 10) for (int k = 0; k < 3; k++) { if ((int)big <= lv[k][0] && k + 1 < 3 && (int)big <= lv[k + 1][0]) continue; double c = 1e30; f = save; codegen1(f, lv[k][0], lv[k][1], &c); if (c < bc) { bc = c; bk = k; } }
  f = save; CFunc r = codegen1(f, lv[bk][0], lv[bk][1], nullptr);
  r.f = &f;
  return r;
}
static CFunc codegen1(Func &f, int thr, int cut, double *probe) {
  scratch = nullptr; if (!f.recursive) { scratch = M.fresh(f.name + ".tmp"); scratch->owner = &f; scratch->size = 0; scratch->defined = true; }
  CG g(f); g.thr = thr; g.cutat = cut;
  g.split_long(); g.split_edges(); set_depths(f); g.liveness(); g.webs(); g.findloops(); g.findA(); g.relevant();
  Config best; best.beam = std::min(O.beam, 8);
  // more than a handful of values at a join: the least used ones start out in memory
  if (!f.recursive) {
    map<int, double> use; for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead) { for (int v : f.b[b].ins) for (int a : f.v[v].a) if (!leaf(f.v[a])) use[g.web[a]] += g.freq((int)b); }
    for (size_t b = 0; b < f.b.size(); b++) {
      if (f.b[b].dead || f.b[b].preds.size() < 2) continue;
      set<int> w; for (int v : g.livein[b]) w.insert(g.web[v]); for (int p : g.phis((int)b)) w.insert(g.web[p]);
      vector<int> l; for (int x : w) if (!best.home.count(x)) l.push_back(x);
      std::sort(l.begin(), l.end(), [&](int x, int y) { return use[x] != use[y] ? use[x] < use[y] : x < y; });
      int over = (int)l.size() - 5; for (int x : l) if (over > 0 && g.homable[x]) { best.home[x] = 1; over--; }
    }
  }
  CFunc cur = g.run(best); vector<Lay> curlay = g.lastlay;
  auto consider = [&](Config &c) { g.limit = cur.ok ? cur.cost : 1e30; CFunc r = g.run(c); g.limit = 1e30; if (r.ok && r.cost < cur.cost - 1e-6) { cur = r; best = c; curlay = g.lastlay; return true; } return false; };
  // candidates
  set<int> cand;
  for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead) { for (int v : g.livein[b]) cand.insert(g.web[v]); for (int p : g.phis((int)b)) cand.insert(g.web[p]); }
  vector<int> cs; for (int w : cand) if (g.homable[w] && !f.recursive) cs.push_back(w);
  {                            // or everything starts out in memory
    Config c = best; for (int w : cs) c.home[w] = 1;
    CFunc r = g.run(c); if (r.ok && (!cur.ok || r.cost < cur.cost)) { cur = r; best = c; curlay = g.lastlay; }
  }
  if (!cur.ok) { best.beam = 400; cur = g.run(best); curlay = g.lastlay; }
  if (probe && getenv("MISER16TIME")) fprintf(stderr, "  %s probe thr %d: ok %d cost %.1f homes %zu of %zu\n", f.name.c_str(), thr, cur.ok, cur.cost, best.home.size(), cs.size());
  if (probe) { *probe = cur.ok ? cur.cost : 1e29; return cur; }
  if (f.opt > 0 && cur.ok) {
    // later rounds look again only at values that share a block with one that changed
    vector<set<int>> rb(f.v.size()); for (size_t b = 0; b < f.b.size(); b++) for (int w : g.rel[b]) rb[w].insert((int)b);
    set<int> hot; bool any = true;
    for (int round = 0; round < 6 && any; round++) {
      any = false; set<int> now; auto touch = [&](int w) { now.insert(rb[w].begin(), rb[w].end()); any = true; };
      if (round < 3) for (auto &a : g.aphis) { Config c = best; if (c.aphi.count(a.first) && c.aphi[a.first] == a.second) continue; c.aphi.clear(); for (auto &x : best.aphi) if (!g.loops[x.first].count(a.first) && !g.loops[a.first].count(x.first)) c.aphi.insert(x); c.aphi[a.first] = a.second; c.home.erase(g.web[a.second]); if (consider(c)) touch(g.web[a.second]); }
      for (int w : cs) {
        if (round) { bool near = false; for (int b : rb[w]) if (hot.count(b)) { near = true; break; } if (!near) continue; }
        bool isa = false; for (auto &a : best.aphi) isa |= g.web[a.second] == w; if (isa) continue;
        Config c = best; if (c.home.count(w)) c.home.erase(w); else c.home[w] = 1; if (consider(c)) touch(w);
      }
      hot = now;
    }
    // Try more stack layouts in compact mode, including joins outside loops.
    // Better alignment avoids spills and exposes repeated instruction sequences.
    if (O.opt) {
      vector<int> js; for (size_t b = 0; b < f.b.size(); b++) if (!f.b[b].dead && !g.edge[b] && f.b[b].preds.size() > 1 && (f.b[b].depth > 0 || f.lambda >= 0.5 || O.maxsw)) js.push_back((int)b);
      std::stable_sort(js.begin(), js.end(), [&](int x, int y) { double p = g.freq(x) * (g.loops.count(x) ? 2 : 1), q = g.freq(y) * (g.loops.count(y) ? 2 : 1); return p > q; });
      bool hotf = f.lambda >= 0.5 || O.maxsw; int total = hotf ? 400 : 30;
      for (int sweep = 0; sweep < (hotf ? 2 : 1); sweep++) for (int h : js) {
        int left = std::min(total, hotf ? 60 : 8); if (left <= 0) break; if (h >= (int)curlay.size() || !curlay[h].set) continue;
        auto tryl = [&](const Lay &L) { left--; total--; Config c = best; c.force[h] = L; return consider(c); };
        size_t n = curlay[h].D.size() + curlay[h].R.size(); if (n < 1) continue; bool junk = false; for (int x : curlay[h].D) junk |= x < 0; for (int x : curlay[h].R) junk |= x < 0; if (junk) continue;
        if (n <= 3 || (n == 4 && hotf)) {
          vector<int> s = curlay[h].D; s.insert(s.end(), curlay[h].R.begin(), curlay[h].R.end()); std::sort(s.begin(), s.end()); Lay base = curlay[h];
          do for (size_t k = 0; k <= n && left > 0; k++) { Lay L = base; L.D.assign(s.begin(), s.begin() + k); L.R.assign(s.begin() + k, s.end()); tryl(L); } while (left > 0 && std::next_permutation(s.begin(), s.end()));
        } else for (bool go = true; go && left > 0;) {
          go = false; Lay b0 = curlay[h]; vector<Lay> nb; int nd = (int)b0.D.size(), nr = (int)b0.R.size();
          auto sw = [&](int i, int j) { Lay L = b0; int &x = i < nd ? L.D[i] : L.R[i - nd], &y = j < nd ? L.D[j] : L.R[j - nd]; std::swap(x, y); nb.push_back(L); };
          for (int d = 1; d < nd + nr; d++) for (int i = nd + nr - 1; i - d >= 0; i--) sw(i - d, i);
          if (nd) { Lay L = b0; L.R.push_back(L.D.back()); L.D.pop_back(); nb.push_back(L); L = b0; L.R.insert(L.R.begin(), L.D.back()); L.D.pop_back(); nb.push_back(L); }
          if (nr) { Lay L = b0; L.D.push_back(L.R.back()); L.R.pop_back(); nb.push_back(L); L = b0; L.D.insert(L.D.begin(), L.R.back()); L.R.pop_back(); nb.push_back(L); }
          for (auto &L : nb) { if (left <= 0) break; if (tryl(L)) { go = true; break; } }
        }
      }
      if (hotf) for (int w : cs) { bool isa = false; for (auto &a : best.aphi) isa |= g.web[a.second] == w; if (isa) continue; Config c = best; if (c.home.count(w)) c.home.erase(w); else c.home[w] = 1; consider(c); }
    }
    for (int bm : {O.beam, O.beam_final}) if (bm > best.beam) { Config c = best; c.beam = bm; consider(c); }
  }
  if (getenv("MISER16TIME")) fprintf(stderr, "%s thr %d: %.2fs blocks %zu cands %zu words %d cost %.0f\n", f.name.c_str(), thr, clock() / 1e6, f.b.size(), cs.size(), cur.words, cur.cost);
  if (getenv("MISER16STOP") && f.name == getenv("MISER16STOP")) exit(1);
  if (!cur.ok) fatal("%s: the function keeps too many values alive at once for the two stacks; split it up%s", f.name.c_str(), f.recursive ? " (recursive functions cannot keep locals in fixed memory)" : "");
  if (scratch) for (auto &b : cur.b) for (auto &m : b.code) if (m.k == MI_LIT && m.sym == scratch) { cur.homes.push_back(scratch); goto found; }
found:
  for (auto &h : best.home) if (g.webhome[h.first]) cur.homes.push_back(g.webhome[h.first]);
  char buf[128]; snprintf(buf, sizeof buf, "%zu homes, %zu A loops", best.home.size(), best.aphi.size()); cur.note = buf;
  verify(f, cur);
  return cur;
}

// Follow the final code with item counts only: stack balance at joins, and depths for the overflow check.
static void verify(Func &f, CFunc &c) {
  map<int, size_t> at; for (size_t i = 0; i < c.b.size(); i++) at[c.b[i].id] = i;
  auto target = [&](int s) { while (!at.count(s)) s = f.b[s].term.t; return s; };
  map<int, pair<int, int>> in; vector<int> st; in[c.b[0].id] = {f.nparam, 0}; st.push_back(c.b[0].id);
  auto go = [&](int s, int d, int r) { s = target(s); auto it = in.find(s); if (it == in.end()) { in[s] = {d, r}; st.push_back(s); } else if (it->second != std::make_pair(d, r)) fatal("internal: %s: stack depth differs at block b%d (%d,%d) (%d,%d)", f.name.c_str(), s, d, r, it->second.first, it->second.second); };
  while (!st.empty()) {
    int b = st.back(); st.pop_back(); int d = in[b].first, r = in[b].second; bool ended = false;
    const CBlock &cb = c.b[at[b]];
    for (auto &m : cb.code) {
      if (m.k == MI_LIT) {
        ++d;
        // A three-word literal pushes two parts before adding them.
        if (!m.sym && litwords(m.val) == 3) c.maxd = std::max(c.maxd, d + 1);
      }
      else if (m.k == MI_CALL) { const Ins *ci = nullptr; (void)ci; int na, nr; if (m.sym == ICALLEE) { na = m.enc >> 8; nr = m.enc & 255; } else { na = m.enc >> 8; nr = m.enc & 255; } c.calls.emplace_back(m.sym, d - na, r); d += nr - na; }
      else if (m.k == MI_JSYM) { c.calls.emplace_back(m.sym, d - (m.enc >> 8), r - 1); ended = true; }
      else if (m.k == MI_ALU) {
        int dd = m.enc >> 5 & 3; if (dd == 1) d++; if (dd == 3) d--;
        bool mul = (m.enc & 0x19) == 0x19; if ((m.enc & 4) && !mul) r--; if (m.enc & 2) r++;
        if (m.enc & 0x80) { ended = true; if (r != 0 || d != f.nret) fatal("internal: %s: returns with %d values and %d on R", f.name.c_str(), d, r); }
      }
      if (d < 0 || r < 0) fatal("internal: %s: stack underflow in block b%d", f.name.c_str(), b);
      c.maxd = std::max(c.maxd, d); c.maxr = std::max(c.maxr, r);
    }
    if (ended) continue;
    if (cb.end == E_JMP) go(cb.t, d, r);
    else if (cb.end == E_JZ) { go(cb.t, d - 1, r); go(cb.f, d - 1, r); }
    else if (cb.end == E_JNA) { go(cb.t, d, r); go(cb.f, d, r); }
    else if (cb.end == E_TABLE) { c.maxd = std::max(c.maxd, d + 1); c.maxr = std::max(c.maxr, r + 1); for (int s : cb.tbl) go(s, d - 1, r); }
  }
}
