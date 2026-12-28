// miser16cc: whole-program part: library, inlining of the call graph into one instruction list,
// size optimization across functions, static frames, stack-depth check, output.
#include <cmath>
#include "cg.hpp"
#include "lib.hpp"
#include "link.hpp"
#include <cstdarg>

Module M; Options O;
[[noreturn]] void fatal(const char *fmt, ...) { va_list ap; va_start(ap, fmt); fprintf(stderr, "miser16cc: error: "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n"); exit(1); }
void warn(const char *fmt, ...) { va_list ap; va_start(ap, fmt); fprintf(stderr, "miser16cc: warning: "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n"); }

Sym *libsym(const char *name) { Sym *s = M.get(name); s->is_func = true; s->lib = true; return s; }

// ---- assembler for asm functions ----
struct AW { const char *n; u16 e; };
static const AW words1[] = {
  // Runtime shorthand for existing ALU combinations. Keep N under N+T,
  // or push a copy of T while issuing the read addressed by T.
  {"+keep", 0x4800}, {"dupload", 0x4028},
  {"nop", 0x4000}, {"dup", 0x4020}, {"over", 0x4120}, {"swap", 0x4140}, {"drop", 0x4160}, {"nip", 0x4060}, {"+", 0x4860}, {"-", 0x4960}, {"+c", 0x4A60}, {"-c", 0x4B60},
  {"and", 0x4360}, {"or", 0x4460}, {"xor", 0x4560}, {"invert", 0x4600}, {"u2/", 0x5000}, {"2/", 0x5100}, {"<", 0x5960}, {"u<", 0x5B60}, {"0=", 0x5D00}, {"0<>", 0x5F00},
  {"ld", 0x4008}, {"lda", 0x4009}, {"qr", 0x4200}, {"q", 0x4220}, {"!", 0x4170}, {"!a", 0x4070}, {"a!", 0x4178}, {"mul", 0x4019}, {"mulh", 0x401D}, {"r@", 0x4220}, {"r>", 0x4224}, {"n>r", 0x4062}, {"rdrop", 0x4004}, {"exit", 0x4080}};

vector<Item> assemble_text(const string &fn, const string &text, int &nextlabel) {
  vector<Item> out; map<string, int> lab;
  auto L = [&](const string &s) { auto it = lab.find(s); if (it != lab.end()) return it->second; return lab[s] = nextlabel++; };
  vector<string> t; string cur; for (char c : text + " ") { if (isspace((unsigned char)c)) { if (!cur.empty()) t.push_back(cur); cur.clear(); } else cur += c; }
  auto isnum = [](const string &s) { char *e; strtol(s.c_str(), &e, 0); return !s.empty() && !*e; };
  auto ins = [&](MI m) { Item i; i.mi = m; out.push_back(i); };
  set<string> defs; for (auto &w : t) if (w.size() > 1 && w.back() == ':') defs.insert(w.substr(0, w.size() - 1));
  for (size_t k = 0; k < t.size(); k++) {
    string w = t[k];
    if (w.size() > 1 && w.back() == ':') { Item i; i.label = L(w.substr(0, w.size() - 1)); out.push_back(i); continue; }
    if (w == "lit" || isnum(w)) {
      if (w == "lit") { if (++k >= t.size()) fatal("%s: asm: lit needs a value", fn.c_str()); w = t[k]; }
      MI m{MI_LIT};
      if (isnum(w)) m.val = (int)(strtol(w.c_str(), nullptr, 0) & 0xffff);
      else { m.sym = M.get(w); if (!m.sym->defined && !m.sym->is_func && w[0] == '_') { m.sym->defined = true; m.sym->size = 1; } m.sym->used = true; }
      ins(m); continue;
    }
    if (w == "jmp" || w == "jz" || w == "jna" || w == "call") {
      if (++k >= t.size()) fatal("%s: asm: %s needs a target", fn.c_str(), w.c_str());
      if (defs.count(t[k])) { MI m{w == "jmp" ? MI_JMP : w == "jz" ? MI_JZ : w == "jna" ? MI_JNA : MI_CALL}; m.val = L(t[k]); ins(m); }
      else { if (w == "jz" || w == "jna") fatal("%s: asm: unknown label %s", fn.c_str(), t[k].c_str()); MI m{w == "jmp" ? MI_JSYM : MI_CALL}; m.sym = M.get(t[k]); m.sym->is_func = true; if (!strncmp(t[k].c_str(), "__", 2)) m.sym->lib = true; ins(m); }
      continue;
    }
    vector<string> mac; if (w == "@") mac = {"ld", "qr"}; else if (w == "@+") mac = {"lda", "q"}; else if (w == "*") mac = {"mul", "qr.pop"}; else if (w == "*h") mac = {"mulh", "qr.pop"}; else mac = {w};
    for (auto &x : mac) {
      size_t dot = x.find('.'); string b = x.substr(0, dot); u16 e = 0; for (auto &a : words1) if (b == a.n) e = a.e;
      if (!e) fatal("%s: asm: unknown word %s", fn.c_str(), w.c_str());
      while (dot != string::npos) {
        size_t n = x.find('.', dot + 1); string s = x.substr(dot + 1, n == string::npos ? n : n - dot - 1); dot = n;
        if (s == "ret") e |= 0x80; else if (s == "p") e |= 4; else if (s == "r") e |= 2; else if (s == "pop") e |= 0x60; else if (s == "lda") e |= 9;
        else fatal("%s: asm: unknown suffix .%s", fn.c_str(), s.c_str());
      }
      if ((b == "mul" || b == "mulh") && !O.mul) fatal("%s: asm uses mul, which needs --mul", fn.c_str());
      ins(MI{MI_ALU, e});
    }
  }
  return out;
}

static const AsmLib *findasm(const string &n) { for (const AsmLib *a = asmlib; a->name; a++) if (n == a->name) return a; return nullptr; }

// ---- instruction properties ----
static bool alu(const MI &m) { return m.k == MI_ALU; }
static bool haz_store(const MI &m) { return alu(m) && (m.enc & 0x18) == 0x10; }
static bool haz_issue(const MI &m) { return alu(m) && ((m.enc & 0x18) == 0x08 || ((m.enc & 0x19) == 0x19)); }
static bool reads_q(const MI &m) { return alu(m) && (m.enc >> 11 & 3) == 0 && (m.enc >> 8 & 7) == 2; }
static bool needs_r(const MI &m) { return m.k == MI_JNA || (alu(m) && (m.enc & 0x80)); }
static bool hazard(const MI &a, const MI &b) { return (haz_store(a) && (reads_q(b) || needs_r(b))) || (haz_issue(a) && needs_r(b)); }
static bool is_ret(const MI &m) { return alu(m) && (m.enc & 0x80); }
static bool ends(const MI &m) { return m.k == MI_JMP || m.k == MI_JSYM || is_ret(m); }
static int wsize(const MI &m) { return m.k == MI_LIT && !m.sym ? litwords(m.val) : 1; }
static int net_r(const MI &m) { if (!alu(m)) return 0; int r = 0; bool mul = (m.enc & 0x19) == 0x19; if ((m.enc & 4) && !mul) r--; if (m.enc & 2) r++; return r; }
static bool uses_ret_r(const MI &m) { return reads_q(m) || net_r(m) || is_ret(m) || m.k == MI_JNA; }

int progwords(const vector<Item> &p) { int n = 0; for (auto &i : p) if (i.label < 0) n += wsize(i.mi); return n; }

struct Linker {
  static constexpr double runtimeWeight = 1e6;
  vector<Item> prog; int nl = 1; map<Sym *, int> flabel;
  int lab(Sym *s) { auto it = flabel.find(s); if (it != flabel.end()) return it->second; return flabel[s] = nl++; }

  void add(CFunc &c, bool ismain) {
    Item l; l.label = lab(c.f->sym); l.fn = c.f->sym; prog.push_back(l);
    map<int, int> bl; auto B = [&](int b) { auto it = bl.find(b); if (it != bl.end()) return it->second; return bl[b] = nl++; };
    for (size_t k = 0; k < c.b.size(); k++) {
      CBlock &b = c.b[k]; int next = k + 1 < c.b.size() ? c.b[k + 1].id : -1;
      Item li; li.label = B(b.id); prog.push_back(li);
      auto ins = [&](MI m) { Item i; i.mi = m; i.depth = b.depth; prog.push_back(i); };
      for (auto &m : b.code) {
        if (ismain && is_ret(m)) { MI x = m; x.enc &= ~0x80; if (x.enc != E_ALU) ins(x); Item h; h.label = nl++; prog.push_back(h); MI j{MI_JMP}; j.val = h.label; ins(j); continue; }
        if (ismain && m.k == MI_JSYM) { MI x = m; x.k = MI_CALL; ins(x); Item h; h.label = nl++; prog.push_back(h); MI j{MI_JMP}; j.val = h.label; ins(j); continue; }
        ins(m);
      }
      if (b.end == E_JMP) { if (b.t != next) { MI m{MI_JMP}; m.val = B(b.t); ins(m); } }
      if (b.end == E_JZ || b.end == E_JNA) { MI m{b.end == E_JZ ? MI_JZ : MI_JNA}; m.val = B(b.t); ins(m); if (b.f != next) { MI j{MI_JMP}; j.val = B(b.f); ins(j); } }
      if (b.end == E_TABLE) {
        int tl = nl++; MI m{MI_LIT}; m.val = 0; Item i; i.mi = m; i.mi.sym = nullptr; i.tab = tl; i.depth = b.depth; prog.push_back(i);
        for (u16 e : {0x4860, 0x4020, 0x4162, 0x41E0}) ins(MI{MI_ALU, e});       // + dup drop.r drop.ret
        Item t; t.label = tl; t.pin = true; prog.push_back(t);
        for (int s : b.tbl) { MI j{MI_JMP}; j.val = B(s); Item x; x.mi = j; x.pin = true; prog.push_back(x); }
      }
    }
  }
  void add_asm(Sym *s, const string &text) { Item l; l.label = lab(s); l.fn = s; prog.push_back(l); auto v = assemble_text(s->name, text, nl); if (v.empty() || (v.back().label < 0 && !ends(v.back().mi))) { if (!v.empty() && v.back().label < 0 && alu(v.back().mi) && !(v.back().mi.enc & 0x1f) && (v.size() < 2 || v[v.size() - 2].label >= 0 || !hazard(v[v.size() - 2].mi, MI{MI_ALU, 0x4080}))) v.back().mi.enc |= 0x80; else { if (!v.empty() && v.back().label < 0 && haz_store(v.back().mi)) { Item n; n.mi = MI{MI_ALU, 0x4000}; v.push_back(n); } Item e; e.mi = MI{MI_ALU, 0x4080}; v.push_back(e); } } for (auto &i : v) prog.push_back(i); }

  // resolve symbol calls and jumps to labels
  void bind() { for (auto &i : prog) if (i.label < 0) { if ((i.mi.k == MI_CALL || i.mi.k == MI_JSYM) && i.mi.sym) { i.mi.val = lab(i.mi.sym == ICALLEE ? libsym("__icall") : i.mi.sym); i.mi.k = i.mi.k == MI_CALL ? MI_CALL : MI_JMP; i.mi.sym = nullptr; i.mi.enc = 0; } } }

  // Keep a wide literal atomic while scheduling around carry chains.
  // Once scheduled, expose its last ALU word so it can also return, or
  // be shared with the tail of another sequence. Addresses stay symbolic.
  void expandLiterals() {
    vector<Item> out;
    out.reserve(prog.size());
    for (Item item : prog) {
      MI &m = item.mi;
      if (item.label < 0 && item.tab < 0 && m.k == MI_LIT && !m.sym) {
        int value = m.val & 0xffff;
        int words = litwords(value);
        if (words == 2) {
          m.val = (value << 1) & 0xffff;
          out.push_back(item);
          m = MI{MI_ALU, 0x5000};  // logical right shift
        } else if (words == 3) {
          int base = value < 0x8000 ? 0x3fff : 0xc000;
          m.val = base;
          out.push_back(item);
          m.val = (value - base) & 0xffff;
          out.push_back(item);
          m = MI{MI_ALU, 0x4860};  // add
        }
      }
      out.push_back(item);
    }
    prog.swap(out);
  }

  bool jumps() {
    bool any = false; map<int, size_t> at; for (size_t i = 0; i < prog.size(); i++) if (prog[i].label >= 0) at[prog[i].label] = i;
    auto first = [&](int l) { size_t i = at[l]; while (i < prog.size() && prog[i].label >= 0) i++; return i; };
    for (size_t k = 0; k < prog.size(); k++) {
      Item &i = prog[k]; if (i.label >= 0) continue;
      if (i.mi.k == MI_JMP || i.mi.k == MI_JZ || i.mi.k == MI_JNA || i.mi.k == MI_CALL) {
        for (int hop = 0; hop < 10; hop++) { size_t f = first(i.mi.val); if (f < prog.size() && prog[f].mi.k == MI_JMP && prog[f].mi.val != i.mi.val && f != k) { i.mi.val = prog[f].mi.val; any = true; } else break; }
      }
      if (i.mi.k == MI_JMP && !i.pin) {            // jump to a lone return: return here
        size_t f = first(i.mi.val); size_t p = k; while (p > 0 && prog[p - 1].label >= 0) p--;
        bool lab = p != k; bool ok = f < prog.size() && is_ret(prog[f].mi) && f != k;
        if (ok && (lab || (p > 0 && hazard(prog[p - 1].mi, prog[f].mi)))) ok = !lab ? false : false;
        if (ok) { i.mi = prog[f].mi; any = true;
          // fold a plain exit into the word before
          if (i.mi.enc == 0x4080 && k > 0 && prog[k - 1].label < 0 && !prog[k - 1].pin && alu(prog[k - 1].mi) && !(prog[k - 1].mi.enc & 0x9f & ~0x18) && ((prog[k - 1].mi.enc & 0x18) == 0) && (k < 2 || prog[k - 2].label >= 0 || !hazard(prog[k - 2].mi, i.mi)) && !(k >= 2 && prog[k - 2].label >= 0 && fallhaz(k - 2))) { prog[k - 1].mi.enc |= 0x80; prog.erase(prog.begin() + k); return true; }
        }
      }
    }
    // remove unreachable instructions and unused labels
    set<int> used; for (auto &i : prog) { if (i.label < 0 && i.mi.k != MI_ALU && i.mi.k != MI_LIT) used.insert(i.mi.val); if (i.tab >= 0) used.insert(i.tab); }
    for (auto &f : keep) used.insert(f);
    vector<Item> out; bool dead = false;
    for (auto &i : prog) {
      if (i.label >= 0) { if (!used.count(i.label)) { any = true; continue; } dead = false; out.push_back(i); continue; }
      if (dead && !i.pin) { any = true; continue; }
      out.push_back(i); if (ends(i.mi)) dead = true;
    }
    prog.swap(out);
    // jump to the next instruction
    out.clear();
    for (size_t k = 0; k < prog.size(); k++) {
      if (prog[k].label < 0 && !prog[k].pin && prog[k].mi.k == MI_JMP) { size_t j = k + 1; bool hit = false; while (j < prog.size() && prog[j].label >= 0) { if (prog[j].label == prog[k].mi.val) hit = true; j++; } if (hit) { any = true; continue; } }
      out.push_back(prog[k]);
    }
    prog.swap(out);
    // jz over a jmp cannot be inverted on this machine; call followed by a lone exit is a jump
    for (size_t k = 0; k + 1 < prog.size(); k++) if (prog[k].label < 0 && prog[k].mi.k == MI_CALL && prog[k + 1].label < 0 && prog[k + 1].mi == MI{MI_ALU, 0x4080}) { prog[k].mi.k = MI_JMP; any = true; }
    return any;
  }
  bool fallhaz(size_t k) { while (k > 0 && prog[k].label >= 0) k--; return prog[k].label < 0 && !ends(prog[k].mi) && (haz_store(prog[k].mi) || haz_issue(prog[k].mi)); }
  set<int> keep;

  // identical block ends that go to the same place are shared
  bool tailmerge() {
    // positions of block ends: an instruction that ends control flow
    struct E { size_t end; }; vector<size_t> e;
    for (size_t k = 0; k < prog.size(); k++) if (prog[k].label < 0 && !prog[k].pin && ends(prog[k].mi)) e.push_back(k);
    int bestlen = 0; size_t A = 0, B = 0;
    for (size_t x = 0; x < e.size(); x++) for (size_t y = x + 1; y < e.size(); y++) {
      if (!(prog[e[x]].mi == prog[e[y]].mi)) continue;
      int len = 0, w = 0; size_t i = e[x], j = e[y];
      while (prog[i].label < 0 && prog[j].label < 0 && !prog[i].pin && !prog[j].pin && prog[i].tab < 0 && prog[j].tab < 0 && prog[i].mi == prog[j].mi && i != j) { len++; w += wsize(prog[i].mi); if (!i || !j) break; i--; j--; if (j <= e[x]) break; }
      if ((prog[e[x]].hot && prog[e[x]].depth > 0) || (prog[e[y]].hot && prog[e[y]].depth > 0)) continue;
      // a loaded word has to be taken by the very next instruction, a jump cannot come between
      while (len) { size_t q = e[y] - len + 1; if (q > 0 && prog[q - 1].label < 0 && haz_issue(prog[q - 1].mi) && reads_q(prog[q].mi)) { w -= wsize(prog[q].mi); len--; } else break; }
      if (w > bestlen && w >= 2) { bestlen = w; A = e[x] - len + 1; B = e[y] - len + 1; last = len; }
    }
    if (bestlen < 2) return false;
    // replace the copy at B by a jump to A
    if (bestlen == 1) return false;
    int l = nl++; Item li; li.label = l; MI j{MI_JMP}; j.val = l; Item ji; ji.mi = j; ji.depth = prog[B].depth; ji.hot = prog[B].hot;
    prog.erase(prog.begin() + B, prog.begin() + B + last); prog.insert(prog.begin() + B, ji);
    prog.insert(prog.begin() + A, li);
    return true;
  }
  int last = 0;

  // Save the exact sequence before folding a return or changing a final
  // call to a jump. This lets a profiled build undo sharing at one site
  // without trying to recognize subroutines in hand-written assembly.
  struct SharedBody { vector<Item> items; int overhead; };
  map<int, SharedBody> shared;
  bool record_bodies = false;

  // repeated straight-line sequences become subroutines
  // fit < 0: whatever saves words. Otherwise the code has to shrink by fit words at the least cost in cycles.
  bool outline(int fit = -1) {
    vector<int> id(prog.size(), -1); map<MI, int> ids; int uniq = 1 << 20;
    for (size_t k = 0; k < prog.size(); k++) {
      Item &i = prog[k];
      if (i.label >= 0 || i.pin || i.tab >= 0 || (i.mi.k != MI_ALU && i.mi.k != MI_LIT && i.mi.k != MI_CALL && !(i.mi.k == MI_JMP)) || (fit < 0 && (i.hot || (i.depth > 0 && O.maxsw == 0)))) { id[k] = uniq++; continue; }
      auto it = ids.find(i.mi); if (it == ids.end()) it = ids.emplace(i.mi, (int)ids.size()).first; id[k] = it->second;
    }
    int n = (int)prog.size(); int bestlen = 0, overhead = 0; double bestscore = 0, bestcost = 0; vector<int> bestpos;
    vector<int> cur; for (int k = 0; k + 2 <= n; k++) if (id[k] < (1 << 20) && id[k + 1] < (1 << 20) && !ends(prog[k].mi)) cur.push_back(k);
    for (int len = 2; len <= 24 && !cur.empty(); len++) {
      std::unordered_map<string, vector<int>> occ;
      for (int k : cur) occ[string((const char *)&id[k], sizeof(int) * len)].push_back(k);
      vector<int> nxt;
      for (auto &o : occ) {
        if (o.second.size() < 2) continue;
        for (int k : o.second) if (k + len < n && id[k + len] < (1 << 20) && !ends(prog[k + len - 1].mi)) nxt.push_back(k);
        int k = o.second[0]; int w = 0, bal = 0; bool ok = true; if (ends(prog[k + len - 1].mi)) continue;
        for (int q = 0; q < len; q++) {
          const MI &m = prog[k + q].mi; w += wsize(m);
          bool qok = q > 0 && haz_issue(prog[k + q - 1].mi);     // reads Q of its own load, not R
          if (reads_q(m) && !qok && bal <= 0) ok = false; if (is_ret(m) || m.k == MI_JMP) ok = false;
          bal += net_r(m); if (bal < 0) ok = false;
        }
        if (!ok || bal != 0) continue;
        if (haz_issue(prog[k + len - 1].mi)) continue;             // the value must be taken inside
        if (reads_q(prog[k].mi)) continue;
        // cost of the subroutine: body plus a return that may fold
        const MI &lm = prog[k + len - 1].mi; bool fold = alu(lm) && !(lm.enc & 0x1f) && !(len >= 2 && (haz_store(prog[k + len - 2].mi) || haz_issue(prog[k + len - 2].mi)));
        int extra = fold || lm.k == MI_CALL ? 0 : haz_store(lm) ? 2 : 1; double pen = 1 + (lm.k == MI_CALL ? 0 : extra);
        vector<int> pos = o.second; if (fit >= 0) std::stable_sort(pos.begin(), pos.end(), [&](int a, int b) { return prog[a].w < prog[b].w; });
        vector<int> use; double cost = 0; vector<int> bu; double bs = 0;
        std::set<int> taken;
        for (int p : pos) {
          auto it = taken.lower_bound(p); if (it != taken.end() && *it < p + len) continue; if (it != taken.begin() && *std::prev(it) > p - len) continue;
          taken.insert(p); use.push_back(p); cost += prog[p].w * pen; int c = (int)use.size(), save = c * w - (c + w + extra); if (save < 1) continue;
          double sc = fit < 0 ? save : std::min(save, std::max(fit, 1)) / (cost + 2.0); if (sc > bs * (1 + 1e-9)) { bs = sc; bu = use; }
        }
        if (bu.empty()) continue;
        // In compact mode, equal savings favor fewer estimated call cycles.
        // When fitting a fixed budget, the score already accounts for cost.
        double tiecost = O.maxsw && fit < 0 ? cost : 0;
        if (bestpos.empty() || bs > bestscore * (1 + 1e-9) ||
            (bs == bestscore && std::tie(tiecost, bu[0]) < std::tie(bestcost, bestpos[0]))) {
          bestscore = bs;
          bestcost = tiecost;
          bestlen = len;
          overhead = 1 + extra;
          bestpos = bu;
        }
      }
      std::sort(nxt.begin(), nxt.end()); cur.swap(nxt);
    }
    if (bestpos.empty()) return false; std::sort(bestpos.begin(), bestpos.end());
    vector<Item> body(prog.begin() + bestpos[0], prog.begin() + bestpos[0] + bestlen); double tw = 0; for (int p : bestpos) tw += prog[p].w;
    int l = nl++; int lv = 0; for (auto &b : body) if (b.label < 0 && (b.mi.k == MI_CALL || b.mi.k == MI_JMP) && level.count(b.mi.val)) lv = std::max(lv, level[b.mi.val]); level[l] = lv + 1; keepout = std::max(keepout, lv + 1);
    for (size_t q = bestpos.size(); q-- > 0;) { Item c; c.mi = MI{MI_CALL}; c.mi.val = l; c.depth = prog[bestpos[q]].depth; c.hot = prog[bestpos[q]].hot; c.w = prog[bestpos[q]].w; prog.erase(prog.begin() + bestpos[q], prog.begin() + bestpos[q] + bestlen); prog.insert(prog.begin() + bestpos[q], c); }
    Item li; li.label = l; li.fn = M.get("(shared)"); prog.push_back(li);
    if (record_bodies) shared.emplace(l, SharedBody{body, overhead});
    MI &lm = body.back().mi;
    if (lm.k == MI_CALL) lm.k = MI_JMP;
    else if (alu(lm) && !(lm.enc & 0x1f) && !(bestlen >= 2 && (haz_store(body[bestlen - 2].mi) || haz_issue(body[bestlen - 2].mi)))) lm.enc |= 0x80;
    else { if (haz_store(lm)) { Item x; x.mi = MI{MI_ALU, 0x4000}; body.push_back(x); } Item x; x.mi = MI{MI_ALU, 0x4080}; body.push_back(x); }
    for (auto &b : body) { b.depth = 0; b.hot = false; b.w = tw; prog.push_back(b); }
    return true;
  }
  int words() { int n = 0; for (size_t k = 0; k < prog.size(); k++) if (prog[k].label < 0) { n += wsize(prog[k].mi); if (k) { size_t p = k; while (p > 0 && prog[p - 1].label >= 0) p--; if (p && !ends(prog[p - 1].mi) && hazard(prog[p - 1].mi, prog[k].mi)) n++; } } return n; }
  int keepout = 0; map<int, int> level;      // how deep outlined sequences call each other

  // "x; exit" becomes "x.ret" when x can carry the return
  bool foldret() {
    bool any = false;
    for (size_t k = 1; k < prog.size(); k++) {
      if (prog[k].label >= 0 || prog[k].mi.k != MI_ALU || prog[k].mi.enc != 0x4080) continue;
      size_t q = k; bool lab = false; while (q > 0 && prog[q - 1].label >= 0) { q--; lab = true; }
      if (!q) continue; q--; MI &x = prog[q].mi; if (x.k != MI_ALU || x.enc & 0x9f || prog[q].label >= 0) continue;
      size_t r = q; while (r > 0 && prog[r - 1].label >= 0) r--;
      MI y = x; y.enc |= 0x80; if (r > 0 && !ends(prog[r - 1].mi) && hazard(prog[r - 1].mi, y)) continue;
      x = y; if (!lab) prog.erase(prog.begin() + k), k--; any = any || !lab;
    }
    return any;
  }
  // Make a jump cheaper by sharing a suffix with the fallthrough path,
  // or by placing a detached target directly after its predecessor.
  bool compactJumps() {
    map<int, size_t> at;
    size_t start = 0;
    for (size_t k = 0; k < prog.size(); ++k) {
      if (prog[k].label < 0) start = k + 1;
      else at[prog[k].label] = start;
    }
    for (size_t j = 0; j < prog.size(); ++j) {
      const Item &from = prog[j];
      if (from.label >= 0 || from.pin || from.mi.k != MI_JMP) continue;
      size_t prev = j;
      bool taken = false;
      while (prev && prog[prev - 1].label >= 0) taken |= keep.count(prog[--prev].label);
      if (taken) continue;
      size_t a = at.at(from.mi.val);
      if (!a || a == j || a == j + 1) continue;
      if (ends(prog[a - 1].mi)) {
        // Blocks already reached by fallthrough cannot move. Never split
        // a table, move the reset entry, or fall into a pending RAM access.
        if (prev && (haz_issue(prog[prev - 1].mi) || haz_store(prog[prev - 1].mi))) continue;
        size_t b = a;
        while (b < prog.size() && !prog[b].pin && prog[b].tab < 0) {
          ++b;
          if (prog[b - 1].label < 0 && ends(prog[b - 1].mi)) break;
        }
        if (a == b || prog[b - 1].label >= 0 || !ends(prog[b - 1].mi) || (a <= j && j < b)) continue;
        prog.erase(prog.begin() + j);
        if (b <= j) std::rotate(prog.begin() + a, prog.begin() + b, prog.begin() + j);
        else std::rotate(prog.begin() + j, prog.begin() + a - 1, prog.begin() + b - 1);
        return true;
      }

      // Match instructions immediately before the jump and before the
      // destination. Move the jump back across one identical instruction.
      if (!j || a == j + 2 || prog[j - 1].label >= 0) continue;
      auto plain = [](const Item &x) {
        return x.label < 0 && !x.pin && x.tab < 0 && !ends(x.mi) && !haz_issue(x.mi);
      };
      if (!plain(prog[j - 1]) || !plain(prog[a - 1]) || !(prog[j - 1].mi == prog[a - 1].mi)) continue;
      // Removing a function's first word can merge two distinct addresses
      // when the new jump disappears on the next cleanup pass.
      prev = j - 1;
      while (prev && prog[prev - 1].label >= 0) taken |= keep.count(prog[--prev].label);
      if (taken) continue;
      if (reads_q(prog[j - 1].mi) && ((j > 1 && fallhaz(j - 2)) || (a > 1 && fallhaz(a - 2)))) continue;
      Item li;
      li.label = nl++;
      prog[j].mi.val = li.label;
      prog.erase(prog.begin() + j - 1);
      prog.insert(prog.begin() + (a < j ? a - 1 : a - 2), li);
      return true;
    }
    return false;
  }
  // The general outliner cannot share sequences that change the depth
  // of the return stack. For these pairs we know exactly where to park
  // the caller PC. Move it through the data stack, put it back above
  // the result, then return. Never use its undefined upper bits as data.
  // Run last so no further outlining treats these calls as R-balanced.
  bool shareShuffles() {
    constexpr u16 swap = 0x4140, fromR = 0x4224, toR = 0x4062, exit = 0x4080;
    constexpr u16 copyPush = 0x4042, drop = 0x4160, swapRet = 0x41c0, dropRet = 0x41e0;
    constexpr u16 load = 0x4008, read = 0x4200, readPush = 0x4262;
    struct Pattern { u16 first, second; vector<u16> body; };
    const Pattern patterns[] = {
      {load, readPush, {load, read, swap, fromR, toR, swap, toR, exit}},
      {toR, toR, {toR, swap, fromR, fromR, toR, toR, swap, toR, exit}},
      {fromR, swap, {fromR, fromR, toR, swapRet}},
      {swap, toR, {fromR, copyPush, toR, dropRet}},
      {swap, fromR, {swap, fromR, fromR, toR, exit}},
      {toR, swap, {swap, fromR, copyPush, toR, drop, swapRet}},
      {fromR, fromR, {fromR, fromR, swap, fromR, toR, exit}},
    };
    vector<Item> helpers;
    for (const Pattern &p : patterns) {
      vector<size_t> positions;
      for (size_t i = 0; i + 1 < prog.size(); ++i) {
        if (prog[i].label >= 0 || prog[i + 1].label >= 0 || prog[i].pin || prog[i + 1].pin ||
            !(prog[i].mi == MI{MI_ALU, p.first}) || !(prog[i + 1].mi == MI{MI_ALU, p.second})) continue;
        // Keep very frequent shuffles inline. The helpers cost several
        // cycles per call, so use the same cutoff as the assembly runtime.
        if (prog[i].w >= runtimeWeight) continue;
        // Q immediately after an issued read or multiply is not R.
        if (p.first == fromR && i && fallhaz(i - 1)) continue;
        positions.push_back(i++);
      }
      if (positions.size() <= p.body.size()) continue;
      Item label;
      label.label = nl++;
      label.fn = M.get("(shared)");
      helpers.push_back(label);
      for (u16 word : p.body) {
        Item item;
        item.mi = MI{MI_ALU, word};
        helpers.push_back(item);
      }
      if (record_bodies) {
        Item first, second;
        first.mi = MI{MI_ALU, p.first};
        second.mi = MI{MI_ALU, p.second};
        shared.emplace(label.label, SharedBody{{first, second}, (int)p.body.size() - 1});
      }
      for (auto it = positions.rbegin(); it != positions.rend(); ++it) {
        prog[*it].mi = MI{MI_CALL, 0, label.label};
        prog.erase(prog.begin() + *it + 1);
      }
    }
    prog.insert(prog.end(), helpers.begin(), helpers.end());
    return !helpers.empty();
  }

  void fixhazards() {
    for (size_t k = 1; k < prog.size(); k++) {
      if (prog[k].label >= 0) continue; size_t p = k; bool lab = false;
      while (p > 0 && prog[p - 1].label >= 0) { p--; lab = true; }
      if (!p || ends(prog[p - 1].mi)) continue; (void)lab;
      if (hazard(prog[p - 1].mi, prog[k].mi)) { Item x; x.mi = MI{MI_ALU, 0x4000}; x.depth = prog[k].depth; prog.insert(prog.begin() + p, x); k++; }
    }
  }

  // At this point all literals occupy one word and the original addresses
  // match the simulated image. Keep the labels symbolic until after copying.
  void inlineHotCalls(const vector<long> &hits, int max_words) {
    if (progwords(prog) != (int)hits.size()) fatal("compact image changed during relinking");
    int space = max_words - (int)hits.size();
    if (space <= 0) return;
    set<int> labels;
    for (const Item &i : prog) if (i.label >= 0) labels.insert(i.label);
    struct Site { size_t index; int words; double benefit; };
    vector<Site> sites;
    size_t pc = 0;
    for (size_t k = 0; k < prog.size(); ++k) {
      const Item &site = prog[k];
      if (site.label >= 0) continue;
      long count = hits.at(pc++);
      if (!count || site.pin || site.mi.k != MI_CALL) continue;
      auto found = shared.find(site.mi.val);
      if (found == shared.end()) continue;
      const auto &body = found->second.items;
      // Jump threading can retire a label after its body was recorded.
      // Keep the short call if a copy would need internal hazard padding.
      bool safe = true;
      for (size_t j = 0; j < body.size(); ++j) {
        const MI &m = body[j].mi;
        if (m.k == MI_CALL && !labels.count(m.val)) safe = false;
        if (j && hazard(body[j - 1].mi, m)) safe = false;
      }
      if (!safe) continue;
      // outline() excludes an incoming Q read and an outstanding load.
      // A trailing store may need a spacer before the next R access.
      size_t next = k + 1;
      while (next < prog.size() && prog[next].label >= 0) ++next;
      int pad = next < prog.size() && hazard(body.back().mi, prog[next].mi);
      // If the preceding call also expands, its last word may be a
      // store. Budget a possible spacer before an exposed R read.
      size_t prev = k;
      while (prev && prog[prev - 1].label >= 0) --prev;
      if (reads_q(body.front().mi) && prev && prog[prev - 1].mi.k == MI_CALL) {
        auto before = shared.find(prog[prev - 1].mi.val);
        if (before != shared.end() && haz_store(before->second.items.back().mi)) ++pad;
      }
      int words = (int)body.size() - 1 + pad;
      sites.push_back({k, words, double(count) * (found->second.overhead - pad) / words});
    }
    // Spend the remaining words in order of estimated cycles saved per
    // word. Stable ordering keeps equal-frequency builds reproducible.
    std::stable_sort(sites.begin(), sites.end(), [](const Site &a, const Site &b) {
      return a.benefit > b.benefit;
    });
    vector<bool> expand(prog.size());
    for (const Site &site : sites) if (site.words <= space) {
      expand[site.index] = true;
      space -= site.words;
    }
    vector<Item> out;
    for (size_t k = 0; k < prog.size(); ++k) {
      if (expand[k]) {
        const auto &body = shared.at(prog[k].mi.val).items;
        out.insert(out.end(), body.begin(), body.end());
      } else out.push_back(prog[k]);
    }
    prog.swap(out);
    fixhazards();
  }
};

// ---- stack depth ----
struct Depth { Sym *nd = nullptr, *nr = nullptr; int d = 0, r = 0; bool done = false, busy = false, rec = false; };

void link(vector<CFunc> &funcs, Output &out, const vector<long> &hits, int max_words) {
  Linker L; Sym *mainsym = M.byname["main"]; if (!mainsym || !mainsym->fn) fatal("there is no function main");
  L.record_bodies = !hits.empty();
  map<Sym *, CFunc *> cf; for (auto &c : funcs) cf[c.f->sym] = &c;
  // main first (address 0), then everything it reaches
  vector<Sym *> order; set<Sym *> seen; std::function<void(Sym *)> visit;
  map<Sym *, vector<Item>> asmcode; bool maincalled = false; map<string, int> ladder;
  auto lad = [&](Sym *s) { const string &n = s->name; for (const char *p : {"__shl", "__shr", "__sar"}) if (n.size() > 5 && !n.compare(0, 5, p) && isdigit((unsigned char)n[5]) && n != "__shl32" && n != "__shr32" && n != "__sar32") { ladder[p] = std::max(ladder[p], atoi(n.c_str() + 5)); return true; } return false; };
  auto refs = [&](const vector<Item> &v) { for (auto &i : v) if (i.label < 0) { if ((i.mi.k == MI_CALL || i.mi.k == MI_JSYM) && i.mi.sym) visit(i.mi.sym); if (i.mi.k == MI_LIT && i.mi.sym) visit(i.mi.sym); } };
  visit = [&](Sym *s) {
    if (s == ICALLEE) s = libsym("__icall");
    if (!s->is_func) { if (!s->used || !seen.count(s)) { s->used = true; seen.insert(s); if (!s->defined && !s->owner) fatal("%s is used but not defined anywhere", s->name.c_str()); for (auto &w : s->init) if (w.sym) visit(w.sym); } return; }
    if (s == mainsym && seen.count(s)) { maincalled = true; return; }
    if (seen.count(s)) return; seen.insert(s); s->used = true;
    if (lad(s)) return;
    auto it = cf.find(s);
    if (it != cf.end()) { order.push_back(s); for (auto &b : it->second->b) for (auto &m : b.code) { if ((m.k == MI_CALL || m.k == MI_JSYM)) visit(m.sym); if (m.k == MI_LIT && m.sym) visit(m.sym); } return; }
    string text; if (s->fn && s->fn->is_asm) text = s->fn->asm_body; else if (const AsmLib *a = findasm(s->name)) text = a->text; else fatal("%s is called but not defined anywhere", s->name.c_str());
    order.push_back(s); int dummy = 0; asmcode[s] = assemble_text(s->name, text, dummy); refs(asmcode[s]);
  };
  visit(mainsym);
  // ---- call graph depth and static frames ----
  map<Sym *, Depth> dep; map<Sym *, int> fbase; bool rec = false;
  vector<Sym *> taken; for (Sym *s : order) if (s->io) taken.push_back(s);
  std::function<Depth &(Sym *)> depth = [&](Sym *s) -> Depth & {
    if (s == ICALLEE) s = libsym("__icall");
    Depth &d = dep[s]; if (d.done) return d; if (d.busy) { d.rec = true; rec = true; return d; } d.busy = true;
    auto it = cf.find(s);
    if (it != cf.end()) {
      d.d = it->second->maxd; d.r = it->second->maxr;
      for (auto &c : it->second->calls) { Sym *t = std::get<0>(c); vector<Sym *> ts; if (t == ICALLEE) { ts = taken; d.r = std::max(d.r, std::get<2>(c) + 2); } else ts = {t}; for (Sym *x : ts) { Depth y = depth(x); if (std::get<1>(c) + y.d > d.d) { d.d = std::get<1>(c) + y.d; d.nd = x; } if (std::get<2>(c) + 1 + y.r > d.r) { d.r = std::get<2>(c) + 1 + y.r; d.nr = x; } } }
    } else {
      // asm: straight scan, following jumps is not needed for the bounded library routines; add its calls
      int cd = 0, md = 0, cr = 0, mr = 0; int np = 4; if (s->fn) np = s->fn->nparam; else if (const AsmLib *a = findasm(s->name)) np = a->np; cd = md = np;
      for (auto &i : asmcode[s]) if (i.label < 0) { const MI &m = i.mi; if (m.k == MI_LIT) cd++; if (m.k == MI_JZ) cd--; if (alu(m)) { int dd = m.enc >> 5 & 3; cd += dd == 1 ? 1 : dd == 3 ? -1 : 0; cr += net_r(m); if (is_ret(m)) { cd = std::max(cd, np); cr = std::max(cr, 0); } } if ((m.k == MI_CALL || m.k == MI_JSYM) && m.sym) { Depth y = depth(m.sym); md = std::max(md, cd + y.d); mr = std::max(mr, cr + 1 + y.r); } if (m.k == MI_CALL && !m.sym) mr = std::max(mr, cr + 5); cr = std::max(cr, 0); md = std::max(md, cd); mr = std::max(mr, cr); }
      d.d = md; d.r = mr;
    }
    d.done = true; d.busy = false; return dep[s];
  };
  Depth md = depth(mainsym);
  for (int w = 0; w < 2; w++) { Sym *s = mainsym; for (int g = 0; s && g < 40; g++) { if (s->fn && !s->fn->is_asm) (w ? out.deepr : out.deepd).push_back(s->fn); s = w ? dep[s].nr : dep[s].nd; } }
  // frames: a function's frame starts above the frames of everything that can be active when it runs
  std::function<void(Sym *, int, int)> place = [&](Sym *s, int base, int lvl) {
    if (s == ICALLEE) { for (Sym *t : taken) place(t, base, lvl); return; }
    if (lvl > 200) return;
    auto fb = fbase.find(s); if (fb != fbase.end() && fb->second >= base) return; fbase[s] = base;
    auto it = cf.find(s); int sz = 0; if (it != cf.end()) { if (!it->second->f->recursive) for (Sym *v : it->second->f->frame) if (v->used) sz += v->size; for (Sym *v : it->second->homes) sz += v->size; for (auto &c : it->second->calls) place(std::get<0>(c), base + (it->second->f->recursive ? 0 : sz), lvl + 1); }
    else for (auto &i : asmcode[s]) if (i.label < 0 && (i.mi.k == MI_CALL || i.mi.k == MI_JSYM) && i.mi.sym) place(i.mi.sym, base + sz, lvl + 1);
  };
  place(mainsym, 0, 0);
  int fsize = 0;
  for (auto &p : fbase) { auto it = cf.find(p.first); if (it == cf.end()) continue; int a = p.second; auto put = [&](Sym *v) { v->addr = a; a += v->size; }; if (!it->second->f->recursive) for (Sym *v : it->second->f->frame) if (v->used) put(v); for (Sym *v : it->second->homes) put(v); fsize = std::max(fsize, a); }
  int dbase = 1 << O.rpw, dend = (1 << O.aw) - (1 << O.spw);
  // globals
  int a = dbase; vector<Sym *> globals;
  for (auto &s : M.syms) if (!s->is_func && !s->owner && s->used) { if (s->name == "__sp") continue; s->addr = a; a += s->size; globals.push_back(s.get()); }
  int gsize = a - dbase;
  for (auto &p : fbase) { auto it = cf.find(p.first); if (it == cf.end()) continue; if (!it->second->f->recursive) for (Sym *v : it->second->f->frame) if (v->used) v->addr += a; for (Sym *v : it->second->homes) v->addr += a; }
  a += fsize;
  Sym *sp = M.byname.count("__sp") ? M.byname["__sp"] : nullptr;
  if (sp && sp->used) { sp->addr = a++; sp->size = 1; sp->defined = true; InitWord w; w.val = (u16)a; sp->init = {w}; globals.push_back(sp); out.softstack = dend - a; }
  if (a > dend) fatal("data does not fit: %d words needed, %d available (raise --aw)", a - dbase, dend - dbase);
  // ---- how often each function runs: from the profile, or guessed from the loops around its calls ----
  map<Sym *, double> count; std::function<void(Sym *, double, int)> flow = [&](Sym *s, double c, int lvl) {
    count[s] += c; auto it = cf.find(s); if (it == cf.end() || lvl > 12 || it->second->f->recursive) return;
    for (auto &b : it->second->b) for (auto &m : b.code) if ((m.k == MI_CALL || m.k == MI_JSYM) && m.sym) { double c2 = c * std::pow(8.0, std::min(5, b.depth)); if (m.sym == ICALLEE) { for (Sym *t : taken) flow(t, c2, lvl + 1); } else flow(m.sym, c2, lvl + 1); }
  };
  bool pf = false; for (auto &c : cf) if (c.second->f->count > 0) pf = true;
  if (pf) for (auto &c : cf) count[c.first] = c.second->f->count; else flow(mainsym, 1, 0);
  // ---- code ----
  if (maincalled) { MI c{MI_CALL}; c.sym = mainsym; Item i; i.mi = c; L.prog.push_back(i); Item h; h.label = L.nl++; L.prog.push_back(h); MI j{MI_JMP}; j.val = h.label; Item ji; ji.mi = j; L.prog.push_back(ji); }
  for (Sym *s : order) {
    auto it = cf.find(s);
    size_t from = L.prog.size();
    if (it != cf.end()) { L.add(*it->second, s == mainsym && !maincalled); for (size_t q = from; q < L.prog.size(); q++) { L.prog[q].hot = it->second->f->hot; L.prog[q].w = std::max(0.1, count[s]) * std::pow(8.0, std::min(5, L.prog[q].depth)); } }
    else { L.add_asm(s, s->fn && s->fn->is_asm ? s->fn->asm_body : findasm(s->name)->text); for (size_t q = from; q < L.prog.size(); q++) L.prog[q].w = Linker::runtimeWeight; }
  }
  for (auto &l : ladder) {
    bool left = l.first == "__shl"; u16 e = left ? 0x4860 : l.first == "__shr" ? 0x5000 : 0x5100;
    for (int k = l.second; k >= 1; k--) { Item li; Sym *s = M.get(l.first + std::to_string(k)); li.label = L.lab(s); li.fn = s; L.prog.push_back(li); if (left) { Item d; d.mi = MI{MI_ALU, 0x4020}; L.prog.push_back(d); } Item x; x.mi = MI{MI_ALU, (u16)(e | (k == 1 ? 0x80 : 0))}; L.prog.push_back(x); }
  }
  for (Sym *s : seen) if (s->is_func && s->io) L.keep.insert(L.lab(s));
  for (auto &i : L.prog) if (i.label < 0 && i.mi.k == MI_LIT && i.mi.sym && i.mi.sym->is_func) L.keep.insert(L.lab(i.mi.sym));
  L.bind();
  L.expandLiterals();
  // Different local variables can occupy the same RAM word in disjoint
  // call frames. Compare their actual literals when sharing compact code.
  // Function addresses and jump tables still depend on instruction layout.
  if (O.maxsw) for (auto &item : L.prog) {
    MI &m = item.mi;
    if (item.label >= 0 || item.tab >= 0 || m.k != MI_LIT || !m.sym || m.sym->is_func) continue;
    int address = (m.sym->addr + m.val) & 0xffff;
    if (litwords(address) != 1) continue;
    m.val = address;
    m.sym = nullptr;
  }
  { int k = 0; while (L.jumps() && k++ < 1000) {} }
  L.foldret();
  if (O.opt > 0) {
    int guard = 0;
    while (guard++ < 1000) { bool c = L.tailmerge(); if (!c && O.outline && (O.opt < 2 || O.maxsw)) c = L.outline(); if (!c) break; int k = 0; while (L.jumps() && k++ < 1000) {} L.foldret(); }
  }
  if (O.outline) for (int guard = 0; guard < 2000; guard++) { int over = L.words() - (1 << O.pw) + 2; if (over <= 0 || !L.outline(over)) break; if (guard % 16 == 0) { int k = 0; while (L.jumps() && k++ < 1000) {} } }
  if (O.maxsw && O.opt) {
    while (L.compactJumps()) {
      for (int k = 0; k < 10 && L.jumps(); ++k) {}
      L.foldret();
    }
  }
  // Compared with the original pair each helper needs at most one
  // additional slot on each stack. Keep the inline form on tight stacks.
  if (O.maxsw && O.opt && O.outline && md.d < (1 << O.spw) && md.r + L.keepout < (1 << O.rpw)
      && L.shareShuffles()) {
    ++md.d;
    ++L.keepout;
    while (L.tailmerge()) {}
  }
  L.foldret(); L.fixhazards();
  if (!hits.empty()) L.inlineHotCalls(hits, max_words);
  md.r += L.keepout;
  // ---- addresses ----
  map<int, int> addr; int pc = 0; for (auto &i : L.prog) if (i.label >= 0) { addr[i.label] = pc; if (i.fn) i.fn->addr = pc; } else pc += wsize(i.mi);
  auto one = [&](int v) { out.code.push_back((u16)(0x8000 | (v & 0x7fff))); };
  string inside = mainsym->name;
  for (auto &i : L.prog) {
    if (i.label >= 0 && i.fn) inside = i.fn->name;
    // the core must have the options that the code uses
    if (i.label < 0 && !O.has_carry && i.mi.k == MI_ALU && (i.mi.enc >> 11 & 3) == 1 && (i.mi.enc >> 9 & 1)) fatal("%s needs the carry flag (HAS_CARRY = 1): 32-bit arithmetic, 32-bit compares and division use it", inside.c_str());
    if (i.label < 0 && !O.has_a && (i.mi.k == MI_JNA || (i.mi.k == MI_ALU && (((i.mi.enc & 0x19) == 0x18) || ((i.mi.enc & 0x19) == 0x09))))) fatal("%s uses the A register (HAS_A = 1)", inside.c_str());
    if (i.label >= 0) { out.labels.push_back({(int)out.code.size(), i.fn ? i.fn->name : "L" + std::to_string(i.label)}); continue; }
    const MI &m = i.mi;
    switch (m.k) {
    case MI_ALU: out.code.push_back(m.enc); break;
    case MI_LIT: {
      int v = m.val; if (m.sym) v = (m.sym->is_func ? addr.at(L.lab(m.sym)) : m.sym->addr) + m.val; if (i.tab >= 0) v = addr.at(i.tab); v &= 0xffff;
      if (litwords(v) != 1) fatal("address %d does not fit one literal", v);
      one(v);
      break;
    }
    case MI_JMP: out.code.push_back((u16)addr.at(m.val)); break;
    case MI_JZ: out.code.push_back((u16)(0x1000 | addr.at(m.val))); break;
    case MI_CALL: out.code.push_back((u16)(0x2000 | addr.at(m.val))); break;
    case MI_JNA: out.code.push_back((u16)(0x3000 | addr.at(m.val))); break;
    case MI_JSYM: fatal("internal: unresolved jump");
    }
  }
  out.data.assign(1 << O.aw, 0);
  for (Sym *s : globals) for (size_t k = 0; k < s->init.size(); k++) { const InitWord &w = s->init[k]; int v = w.val; if (w.sym) v += w.sym->is_func ? addr.at(L.lab(w.sym)) : w.sym->addr; out.data[s->addr + k] = (u16)v; }
  for (Sym *s : globals) out.vars.push_back({s->addr, s->size, s->name});
  std::sort(out.vars.begin(), out.vars.end());
  out.gsize = gsize; out.fsize = fsize; out.dused = a - dbase; out.dfree = dend - a; out.maxd = md.d; out.maxr = md.r; out.recursive = rec;
  for (Sym *s : order) { auto it = cf.find(s); if (it != cf.end()) out.funcs.push_back({s->name, it->second->words, it->second->maxd, it->second->note}); }
  if ((int)out.code.size() > 1 << O.pw) out.toobig = true;
}
