// miser16cc: C compiler for Miser 16 CPU (ISA 1.0). Front end from widcc (MIT); see fe/LICENSE-widcc.
#include <atomic>
#include <fstream>
#include <thread>
#include "link.hpp"
#include "lib.hpp"
#include <unistd.h>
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

// what the front end expects from its driver
extern "C" {
StringArray include_paths, iquote_paths; char *argv0;
bool opt_E, opt_fpic, opt_fpie, opt_fcommon = true, opt_reuse_stack = true, opt_g, opt_func_sections, opt_data_sections, opt_werror, opt_cc1_asm_pp, opt_char8, opt_byte_sizeof; StdVer opt_std = STD_C11;
static const Header *hdr(const char *p) { const char *k = strncmp(p, "<builtin>/", 10) ? nullptr : p + 10; if (k) for (const Header *h = headers; h->name; h++) if (!strcmp(h->name, k)) return h; return nullptr; }
char *builtin_file(char *path) { const Header *h = hdr(path); if (h) return (char *)h->text; if (!strcmp(path, "<library>")) return (char *)clib_source; return nullptr; }
bool miser16_file_exists(char *path) { return hdr(path) || access(path, R_OK) == 0; }
bool in_sysincl_path(char *path) { return !strncmp(path, "<builtin>/", 10); }
int align_to(int n, int a) { return (n + a - 1) / a * a; }
}
void gen_unit(Obj *prog, bool lib);

static vector<pair<string, string>> defines;
static void unit(const string &path, bool lib) {
  reset_macros(); reset_parser(); init_macros(); init_ty_miser16();
  if (O.mul) define_macro((char *)"__MUL__", (char *)"1");
  if (!lib) for (auto &d : defines) define_macro(strdup(d.first.c_str()), strdup(d.second.c_str()));
  static int n = 0; string nm = "<builtins" + std::to_string(n++) + ">"; Token *last;
  Token *head = tokenize(add_input_file(strdup(nm.c_str()), (char *)"typedef int *__builtin_va_list;\n", nullptr), &last);
  Token *t = tokenize_file(strdup(path.c_str()), nullptr, nullptr);
  if (!t) fatal("cannot open %s", path.c_str());
  last->next = t;
  Obj *prog = parse(preprocess(head, strdup(path.c_str())));
  gen_unit(prog, lib);
}

static void usage() {
  puts("usage: miser16cc [options] file.c ...\n"
       "  -o NAME        write NAME.hex (code), NAME.data.hex (data RAM) and NAME.lst (listing); default: a\n"
       "  -O0 -O1 -O2    fast compile / small code (default) / fast code\n"
       "  --pw N --aw N  code and data address bits of the core (default 9 9: 512 instructions, 512 words)\n"
       "  --spw N --rpw N  stack depth bits (default 5 5)\n"
       "  --mul          the core has MUL = 1\n"
       "  --no-a         the core has HAS_A = 0          --no-carry   HAS_CARRY = 0 (then no 32-bit math)\n"
       "  -I DIR  -D NAME[=VALUE]                        --run [N]    run on the built-in model (at most N cycles)\n"
       "  --compact      optimize across calls and share repeated code inside loops\n"
       "  --beam N       search width (default 24, or 64 with --compact)\n"
       "  --profile FILE, --write-profile FILE, --hot SHARE, --hot-opt N   see docs/user-guide.md, section Profiles\n"
       "  --max-bytes N  inline hot calls up to N code bytes with --compact --profile FILE\n"
       "  --byte-sizeof  char is 8 bits wide and sizeof counts bytes (one byte still fills a word)\n"
       "  --version\n"
       "  -v             per-function report             --dump       print the intermediate form");
  exit(0);
}

static void find_recursion() {
  // strongly connected components of the call graph; an indirect call may reach any function whose address is taken
  vector<Func *> fs; map<Sym *, int> idx; for (auto &f : M.funcs) { idx[f->sym] = (int)fs.size(); fs.push_back(f.get()); }
  int n = (int)fs.size(); vector<set<int>> g(n); set<int> taken;
  auto take = [&](Sym *s) { if (s && idx.count(s)) taken.insert(idx[s]); };
  for (auto &f : M.funcs) for (auto &i : f->v) if (i.op == O_FADDR) { take(i.sym); i.sym->io = 1; }
  for (auto &s : M.syms) for (auto &w : s->init) if (w.sym && w.sym->is_func) { take(w.sym); w.sym->io = 1; }
  for (int k = 0; k < n; k++) for (auto &i : fs[k]->v) { if (i.op == O_CALL && idx.count(i.sym)) g[k].insert(idx[i.sym]); if (i.op == O_ICALL) g[k].insert(taken.begin(), taken.end()); }
  for (int k = 0; k < n; k++) { vector<char> seen(n, 0); vector<int> st(g[k].begin(), g[k].end()); bool rec = false; while (!st.empty()) { int x = st.back(); st.pop_back(); if (x == k) { rec = true; break; } if (seen[x]) continue; seen[x] = 1; for (int y : g[x]) st.push_back(y); } fs[k]->recursive = rec; }
}

// locals of recursive functions that need an address live on a software stack
static void softframe(Func &f) {
  if (!f.recursive || f.frame.empty()) return;
  Sym *sp = M.get("__sp"); sp->defined = true; sp->size = 1; map<Sym *, int> off; int n = 0; for (Sym *s : f.frame) { off[s] = n; n += s->size; }
  int a = f.add(-1, O_GADDR, {}, 0, sp), old = f.add(-1, O_LOAD, {a}), k = f.add(-1, O_CONST, {}, n), nw = f.add(-1, O_ADD, {old, k}), st = f.add(-1, O_STORE, {a, nw});
  for (int v : {a, old, k, nw, st}) f.v[v].blk = 0;
  auto &b0 = f.b[0].ins; size_t p = 0; while (p < b0.size() && f.v[b0[p]].op == O_PARAM) p++;
  b0.insert(b0.begin() + p, {a, old, k, nw, st});
  for (size_t b = 0; b < f.b.size(); b++) {
    vector<int> out;
    for (int v : f.b[b].ins) { Ins &i = f.v[v]; if (i.op == O_GADDR && off.count(i.sym)) { int c = f.add(-1, O_CONST, {}, (off[i.sym] + f.v[v].imm) & 0xffff); f.v[c].blk = (int)b; out.push_back(c); f.v[v].op = O_ADD; f.v[v].a = {old, c}; f.v[v].sym = nullptr; f.v[v].imm = 0; } out.push_back(v); }
    if (f.b[b].term.k == T_RET) { int s = f.add(-1, O_STORE, {a, old}); f.v[s].blk = (int)b; out.push_back(s); }
    f.b[b].ins = out;
  }
  f.frame.clear();
}

// A global with an initializer and only direct nonvolatile reads has a
// known value throughout the program. An address in a data initializer,
// an indirect use, or a store through any field disqualifies the whole object.
static void fold_readonly(const vector<Func *> &work) {
  set<Sym *> escaped;
  for (auto &s : M.syms)
    for (const InitWord &w : s->init) if (w.sym) escaped.insert(w.sym);
  for (Func *f : work) {
    if (f->is_asm) return;
    auto escape = [&](int v) {
      if (v >= 0 && f->v[v].op == O_GADDR) escaped.insert(f->v[v].sym);
    };
    for (const Block &b : f->b) if (!b.dead) {
      for (auto list : {&b.ins, &b.phis}) for (int v : *list) {
        const Ins &i = f->v[v];
        if (i.op != O_LOAD || i.vol) for (int arg : i.a) escape(arg);
      }
      escape(b.term.c);
      for (int v : b.term.vals) escape(v);
    }
  }
  for (Func *f : work) {
    bool changed = false;
    for (const Block &b : f->b) if (!b.dead) for (int v : b.ins) {
      Ins &i = f->v[v];
      if (i.op != O_LOAD || i.vol) continue;
      const Ins &addr = f->v[i.a[0]];
      if (addr.op != O_GADDR || addr.sym->owner || escaped.count(addr.sym) ||
          (size_t)addr.imm >= addr.sym->init.size()) continue;
      const InitWord &word = addr.sym->init[addr.imm];
      if (word.sym) continue;
      i.op = O_CONST;
      i.a.clear();
      i.imm = word.val;
      changed = true;
    }
    if (changed) optimize(*f);
  }
}

// When every direct caller discards the result, a closed program can use
// the void calling convention. Keep the ABI of indirect and assembly calls.
static void discard_results(const vector<Func *> &work, Func *entry) {
  map<Func *, vector<Ins *>> calls;
  set<Func *> keep;
  for (Func *caller : work) {
    if (caller->is_asm) return;
    vector<bool> used(caller->v.size());
    for (auto &block : caller->b) if (!block.dead) {
      for (auto list : {&block.ins, &block.phis})
        for (int id : *list) for (int arg : caller->v[id].a) used[arg] = true;
      if (block.term.c >= 0) used[block.term.c] = true;
      for (int id : block.term.vals) used[id] = true;
    }
    for (auto &block : caller->b) if (!block.dead) for (int id : block.ins) {
      Ins &call = caller->v[id];
      if (call.op != O_CALL || !call.sym->fn || call.sym->lib) continue;
      Func *target = call.sym->fn;
      if (target == entry || call.sym->io || !target->nret) continue;
      if (used[id]) keep.insert(target);
      calls[target].push_back(&call);
    }
  }
  for (auto &[target, sites] : calls) {
    if (keep.count(target)) continue;
    for (Ins *call : sites) call->imm = 0;
    target->nret = 0;
    for (Block &block : target->b) if (block.term.k == T_RET) block.term.vals.clear();
  }
  for (Func *target : work)
    if (calls.count(target) && !keep.count(target)) optimize(*target);
}

// After inlining, a frame object has a fixed address for the rest of the
// build. A direct callee receiving the same constant or address every time
// can materialize it where needed instead of carrying it through its loops.
static void fixed_args(const vector<Func *> &work, Func *entry) {
  map<Func *, vector<pair<Func *, Ins *>>> calls;
  for (Func *caller : work) {
    if (caller->is_asm) return;
    for (const Block &b : caller->b) if (!b.dead) for (int v : b.ins) {
      Ins &i = caller->v[v];
      if (i.op != O_CALL || i.sym->lib || !i.sym->fn || i.sym->io || i.sym->fn == entry) continue;
      calls[i.sym->fn].emplace_back(caller, &i);
    }
  }
  set<Func *> changed;
  for (Func *target : work) {
    auto &sites = calls[target];
    if (sites.empty() || target->recursive || target->lib) continue;
    if (std::any_of(sites.begin(), sites.end(), [&](auto site) {
          return site.second->a.size() != (size_t)target->nparam;
        })) continue;
    for (int arg = target->nparam - 1; arg >= 0; --arg) {
      const Ins value = sites.front().first->v[sites.front().second->a[arg]];
      if (value.op != O_CONST && value.op != O_GADDR) continue;
      bool same = true;
      for (auto [caller, call] : sites) {
        const Ins &other = caller->v[call->a[arg]];
        if (other.op != value.op || other.imm != value.imm || other.sym != value.sym) same = false;
      }
      if (!same) continue;
      for (Ins &i : target->v) if (i.op == O_PARAM) {
        if (i.imm == arg) {
          i.op = value.op;
          i.imm = value.imm;
          i.sym = value.sym;
        } else if (i.imm > arg) --i.imm;
      }
      --target->nparam;
      for (auto [caller, call] : sites) call->a.erase(call->a.begin() + arg);
      changed.insert(target);
    }
  }
  for (Func *f : work) if (changed.count(f)) optimize(*f);
}

// Preserve the original function-count prefix for ordinary --profile
// builds. A budgeted compact build needs the exact code and per-PC counts.
static const char *site_header = "#miser16-sites-v1 word hits";
static vector<long> site_counts(const string &path, const vector<u16> &code) {
  std::ifstream input(path);
  if (!input) fatal("cannot read the profile %s", path.c_str());
  string line;
  while (std::getline(input, line) && line != site_header) {}
  if (line != site_header) fatal("missing call counts: train with --compact --run --write-profile FILE");
  vector<long> hits;
  for (u16 word : code) {
    int expected;
    long count;
    if (!(input >> expected >> count) || expected != word || count < 0)
      fatal("invalid or stale profile at word %zu: regenerate it with the same compiler and options", hits.size());
    hits.push_back(count);
  }
  if (input >> line) fatal("profile is longer than the compact image: regenerate it");
  return hits;
}

int main(int argc, char **argv) {
  bool explicit_beam = false;
  int max_bytes = 0;
  argv0 = argv[0]; vector<string> files; string out = "a", profin, profout; bool run = false; long maxc = 100000000; vector<string> inc;
  for (int i = 1; i < argc; i++) {
    string a = argv[i]; auto arg = [&]() -> string { if (i + 1 >= argc) fatal("%s needs a value", a.c_str()); return argv[++i]; };
    if (a == "-h" || a == "--help") usage(); else if (a == "--version") { puts("miser16cc 1.0 for Miser 16 CPU ISA 1.0"); return 0; }
    else if (a == "-o") out = arg();
    else if (a == "-O0") O.opt = 0; else if (a == "-O1" || a == "-Os" || a == "-O") O.opt = 1; else if (a == "-O2" || a == "-O3") { O.opt = 2; O.lambda = 1; }
    else if (a == "--pw") O.pw = atoi(arg().c_str()); else if (a == "--aw") O.aw = atoi(arg().c_str()); else if (a == "--spw") O.spw = atoi(arg().c_str()); else if (a == "--rpw") O.rpw = atoi(arg().c_str());
    else if (a == "--mul") O.mul = true; else if (a == "--no-a") O.has_a = false; else if (a == "--no-carry") O.has_carry = false;
    else if (a == "--beam") { O.beam = atoi(arg().c_str()); explicit_beam = true; } else if (a == "--lambda") O.lambda = atof(arg().c_str());
    else if (a == "--char8") opt_char8 = true; else if (a == "--byte-sizeof") opt_byte_sizeof = opt_char8 = true;
    else if (a == "--compact") O.maxsw = 1; else if (a == "--no-outline") O.outline = false;
    else if (a == "--max-bytes") {
      string value = arg();
      char *end;
      long bytes = strtol(value.c_str(), &end, 10);
      if (*end || bytes < 2 || bytes > 8192) fatal("--max-bytes expects a code budget from 2 to 8192");
      max_bytes = (int)bytes;
    }
    else if (a == "-fno-strict-aliasing") O.strict_alias = false; else if (a == "-fno-inline") O.inlining = false; else if (a == "-fno-loops") O.loops = false;
    else if (a == "--profile") profin = arg(); else if (a == "--write-profile") profout = arg(); else if (a == "--hot-opt") O.hotopt = atoi(arg().c_str()); else if (a == "--hot") O.hotcut = atof(arg().c_str());
    else if (a == "-v") O.verbose = true; else if (a == "--dump") O.dump = true;
    else if (a == "--run") { run = true; if (i + 1 < argc && isdigit((unsigned char)argv[i + 1][0])) maxc = atol(argv[++i]); }
    else if (a.compare(0, 2, "-I") == 0) inc.push_back(a.size() > 2 ? a.substr(2) : arg());
    else if (a.compare(0, 2, "-D") == 0) { string d = a.size() > 2 ? a.substr(2) : arg(); size_t e = d.find('='); defines.push_back({d.substr(0, e), e == string::npos ? "1" : d.substr(e + 1)}); }
    else if (a[0] == '-' && a.size() > 1) fatal("unknown option %s (try --help)", a.c_str());
    else files.push_back(a);
  }
  if (files.empty()) usage();
  if (max_bytes && (!O.maxsw || profin.empty() || !O.outline || !O.opt))
    fatal("--max-bytes needs --compact --profile FILE with optimization and code sharing enabled");
  if (O.maxsw && !explicit_beam) O.beam = 64;
  O.beam_final = O.beam * 3;
  if (O.pw < 9 || O.pw > 12) fatal("--pw must be 9 to 12"); if (O.aw < 9 || O.aw > 14) fatal("--aw must be 9 to 14 here (one literal must reach every address)");
  if (O.aw < std::max(O.spw, O.rpw) + 2) fatal("--aw is too small for the stacks");
  for (auto &d : inc) strarray_push(&include_paths, strdup(d.c_str()));
  strarray_push(&include_paths, (char *)"<builtin>");
  for (auto &f : files) unit(f, false);
  auto undefined = [&]() { for (auto &s : M.syms) if (s->is_func && !s->defined && s.get() != ICALLEE) { bool have = false; for (const AsmLib *a = asmlib; a->name; a++) have |= s->name == a->name; if (!have) return true; } return false; };
  bool libdone = false; vector<CFunc> code; set<Func *> done;
  Sym *ms = M.byname.count("main") ? M.byname["main"] : nullptr; if (!ms || !ms->fn) fatal("there is no function main");
  if (undefined()) { unit("<library>", true); libdone = true; }
  if (!O.strict_alias) for (auto &f : M.funcs) for (auto &i : f->v) i.tc = 0;
  find_recursion();
  // how hard to work on each function
  map<string, double> prof, profc;
  if (!profin.empty() && !max_bytes) {
    std::ifstream pf(profin);
    if (!pf) fatal("cannot read the profile %s", profin.c_str());
    string name;
    double cycles, calls;
    while (pf >> name && name[0] != '#' && pf >> cycles >> calls) {
      prof[name] = cycles;
      profc[name] = calls;
    }
  }
  double ptot = 0; for (auto &q : prof) ptot += q.second;
  auto level = [&](Func &f) { f.opt = O.opt; f.lambda = O.lambda; if (!prof.empty()) { bool h = prof.count(f.name) && prof[f.name] > ptot * O.hotcut; f.opt = h ? O.hotopt : 1; f.lambda = h ? 1 : 0.02; f.hot = h; f.count = profc.count(f.name) ? profc[f.name] : 0; } else f.hot = f.opt >= 2; };
  for (auto &f : M.funcs) level(*f);
  // optimize and generate everything main can reach
  vector<Func *> work{ms->fn}; set<Func *> queued{ms->fn};
  auto enqueue = [&](Sym *s) { if (!s) return; if (!s->fn && s->lib && !libdone) { bool have = false; for (const AsmLib *a = asmlib; a->name; a++) have |= s->name == a->name; if (!have && !isdigit((unsigned char)s->name.back())) { unit("<library>", true); libdone = true; find_recursion(); for (auto &f : M.funcs) level(*f); } else if (!have && s->name.size() > 6 && !s->name.compare(s->name.size() - 2, 2, "32")) { unit("<library>", true); libdone = true; find_recursion(); for (auto &f : M.funcs) level(*f); } } if (s->fn && queued.insert(s->fn).second) work.push_back(s->fn); };
  set<Sym *> dseen; std::function<void(Sym *)> data = [&](Sym *s) { if (!dseen.insert(s).second) return; for (auto &w : s->init) if (w.sym) { if (w.sym->is_func) enqueue(w.sym); else data(w.sym); } };
  auto refs = [&](Func &f) {
    if (f.is_asm) { int d = 0; extern vector<Item> assemble_text(const string &, const string &, int &); for (auto &i : assemble_text(f.name, f.asm_body, d)) if (i.label < 0 && i.mi.sym) { if (i.mi.sym->is_func) enqueue(i.mi.sym); else data(i.mi.sym); } return; }
    auto u = [&](int a) { if (a < 0 || !f.v[a].sym || f.v[a].op == O_CALL) return; if (f.v[a].sym->is_func) enqueue(f.v[a].sym); else { f.v[a].sym->used = true; data(f.v[a].sym); } };
    for (auto &b : f.b) if (!b.dead) {
      for (int v : b.ins) { if (f.v[v].op == O_CALL) enqueue(f.v[v].sym); for (int a : f.v[v].a) u(a); }
      for (int x : b.term.vals) u(x); u(b.term.c); for (int p : b.phis) for (int a : f.v[p].a) u(a);
    }
  };
  // machine-independent work first, then callees into callers, then loops; library code that lowering brings in follows
  size_t k = 0; for (; k < work.size(); k++) { if (!work[k]->is_asm) { softframe(*work[k]); optimize(*work[k]); } refs(*work[k]); }
  if (O.opt && O.maxsw) {
    fold_readonly(work);
    discard_results(work, ms->fn);
  }
  if (O.opt && O.inlining) {
    map<Sym *, int> ncall; for (Func *f : work) for (auto &b : f->b) if (!b.dead) for (int v : b.ins) if (f->v[v].op == O_CALL) ncall[f->v[v].sym]++;
    for (Func *f : work) for (auto &i : f->v) if (i.op == O_FADDR) ncall[i.sym] += 2;
    for (auto &sy : M.syms) for (auto &w : sy->init) if (w.sym && w.sym->is_func) ncall[w.sym] += 2;
    set<Func *> done1; std::function<void(Func *)> inl = [&](Func *f) {
      if (!done1.insert(f).second || f->is_asm) return; bool any = false; int budget = f->opt >= 2 ? 160 : 60;
      for (int guard = 0; guard < 60; guard++) {
        bool hit = false;
        for (size_t b = 0; b < f->b.size() && !hit; b++) if (!f->b[b].dead) for (int v : f->b[b].ins) {
          const Ins &i = f->v[v]; if (i.op != O_CALL || !i.sym->fn || i.sym->fn->is_asm || i.sym->fn == f) continue; Func *g = i.sym->fn; if (i.sym->lib && i.sym->name.size() > 6 && !i.sym->name.compare(i.sym->name.size() - 2, 2, "32")) continue;   // the loop optimizer knows these by name
          inl(g);
          if (g->recursive || g->noinl || (f->recursive && !g->frame.empty())) continue;
          int sz = irsize(*g); bool once = ncall[i.sym] == 1; int lim = once ? (f->opt >= 2 ? 90 : 30) : f->opt >= 2 ? (f->b[b].depth > 0 ? 14 : (int)i.a.size() + i.imm + 1) : (int)i.a.size() + i.imm;
          // Try constant arguments before judging a small callee by the
          // cost of branches this particular caller can never take.
          Func simplified;
          if (O.maxsw && sz > lim && sz <= 64 && g->nparam > 0 &&
              i.a.size() == (size_t)g->nparam &&
              std::any_of(i.a.begin(), i.a.end(), [&](int arg) { return f->v[arg].op == O_CONST; })) {
            simplified = *g;
            for (Ins &param : simplified.v) if (param.op == O_PARAM) {
              const Ins &arg = f->v[i.a[param.imm]];
              if (arg.op == O_CONST) {
                param.op = O_CONST;
                param.imm = arg.imm;
              }
            }
            optimize(simplified);
            sz = irsize(simplified);
            g = &simplified;
          }
          if (sz > lim || sz > budget) continue; budget -= sz;
          for (auto &gb : g->b) if (!gb.dead) for (int w : gb.ins) if (g->v[w].op == O_CALL && !once) ncall[g->v[w].sym]++;
          if (inline_call(*f, v, *g)) { hit = any = true; break; }
        }
        if (!hit) break; optimize(*f);
      }
    };
    for (size_t q = 0; q < work.size(); q++) inl(work[q]);
    work.assign(1, ms->fn); queued = {ms->fn}; dseen.clear();
  } else { work.assign(1, ms->fn); queued = {ms->fn}; dseen.clear(); }
  if (O.opt && O.maxsw) {
    for (size_t j = 0; j < work.size(); ++j) refs(*work[j]);
    fixed_args(work, ms->fn);
    work.assign(1, ms->fn); queued = {ms->fn}; dseen.clear();
  }
  // with a multiplier the 16 x 16 -> 32 products are short enough to go inline in fast code
  map<string, Func> mulfn; if (O.mul && O.opt && O.inlining) for (const char *n : {"__umul32", "__smul32"}) if (M.byname.count(n) && M.byname[n]->fn) { mulfn[n] = *M.byname[n]->fn; optimize(mulfn[n]); }
  auto inlinemul = [&](Func &f) {
    if (f.opt < 2 && !f.hot || mulfn.empty()) return; bool any = false;
    for (int guard = 0; guard < 20; guard++) {
      bool hit = false;
      for (size_t b = 0; b < f.b.size() && !hit; b++) if (!f.b[b].dead) for (int v : f.b[b].ins) if (f.v[v].op == O_CALL && mulfn.count(f.v[v].sym->name) && f.v[v].sym->fn != &f) { hit = inline_call(f, v, mulfn[f.v[v].sym->name]); break; }
      if (!hit) break; any = true;
    }
    if (any) optimize(f);
  };
  auto needs_lowering = [](const Func &f) {
    for (const Block &b : f.b) if (!b.dead) for (int v : b.ins) {
      Op op = f.v[v].op;
      if (op == O_MUL || op == O_SHL || op == O_SHR || op == O_SAR) return true;
    }
    return false;
  };
  for (k = 0; k < work.size(); k++) {
    Func &f = *work[k]; if (f.is_asm) { refs(f); continue; }
    if (!done.count(&f)) { done.insert(&f); if (O.opt) { loopopt(f); inlinemul(f); } else { optimize(f); for (auto &i : f.v) if (i.op == O_ASSUME) i = Ins(); } lower(f); optimize(f);
      for (int again = 0; again < 5 && needs_lowering(f); again++) {
        lower(f);
        if (again < 4) optimize(f);
      }
    }
    if (O.dump) dump(f, stdout);
    refs(f);
  }
  if (O.maxsw && O.opt) {
    compact_calls(work, ms->fn);
    // Reoptimizing a caller can turn a multiplication into a shift again.
    // Select instructions for any such operations before stack scheduling.
    for (size_t j = 0; j < work.size(); ++j) {
      Func &f = *work[j];
      if (!f.is_asm && needs_lowering(f)) lower(f);
      refs(f);
    }
  }
  vector<Func *> cf; for (Func *f : work) if (!f->is_asm) cf.push_back(f);
  code.resize(cf.size()); vector<Func> keep; for (Func *f : cf) keep.push_back(*f);
  vector<size_t> todo; for (size_t q = 0; q < cf.size(); q++) todo.push_back(q);
  auto generate = [&] {
    std::atomic<size_t> nextf{0}; vector<std::thread> th; int nt = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    for (int t = 0; t < nt; t++) th.emplace_back([&] { for (size_t q; (q = nextf++) < todo.size();) code[todo[q]] = codegen(*cf[todo[q]]); });
    for (auto &t : th) t.join();
  };
  generate(); Output o; link(code, o);
  // a call chain that does not fit the hardware stacks: its functions get less room, and use memory instead
  for (int guard = 0; guard < 12 && ((o.maxd > 1 << O.spw && !o.recursive) || (o.maxr > 1 << O.rpw && !o.recursive)); guard++) {
    todo.clear(); auto squeeze = [&](vector<Func *> &ch, int over, bool d) {
      vector<pair<int, size_t>> l; for (Func *f : ch) for (size_t q = 0; q < cf.size(); q++) if (cf[q] == f) l.push_back({d ? code[q].maxd : code[q].maxr, q});
      std::sort(l.rbegin(), l.rend()); for (auto &x : l) { if (over <= 0) break; Func &f = *cf[x.second]; int lo = d ? 6 : 1, now = std::min(x.first, d ? f.capd : f.capr); if (now <= lo) continue; int cut = std::min(std::max(1, over / 2), now - lo); (d ? f.capd : f.capr) = now - cut; over -= cut; if (!std::count(todo.begin(), todo.end(), x.second)) todo.push_back(x.second); }
    };
    if (o.maxd > 1 << O.spw) squeeze(o.deepd, o.maxd - (1 << O.spw), true); if (o.maxr > 1 << O.rpw) squeeze(o.deepr, o.maxr - (1 << O.rpw), false);
    if (todo.empty()) break; for (size_t q : todo) { int cd = cf[q]->capd, cr = cf[q]->capr; *cf[q] = keep[q]; cf[q]->capd = cd; cf[q]->capr = cr; }
    generate(); Output n; link(code, n); o = n;
  }
  if (max_bytes) {
    if ((int)o.code.size() > max_bytes / 2)
      fatal("compact image needs %zu bytes, exceeding --max-bytes %d", o.code.size() * 2, max_bytes);
    auto hits = site_counts(profin, o.code);
    Output tuned;
    link(code, tuned, hits, std::min(max_bytes / 2, 1 << O.pw));
    if ((int)tuned.code.size() > max_bytes / 2) fatal("profiled image exceeds --max-bytes %d", max_bytes);
    o = std::move(tuned);
  }
  if (O.verbose) {
    printf("%-24s %6s %6s\n", "function", "words", "stack"); for (auto &f : o.funcs) printf("%-24s %6d %6d  %s\n", std::get<0>(f).c_str(), std::get<1>(f), std::get<2>(f), std::get<3>(f).c_str());
  }
  printf("code %zu of %d words, data %d of %d words (globals %d, locals %d), stacks: data %d%s, return %d%s of %d\n", o.code.size(), 1 << O.pw, o.dused, o.dused + o.dfree, o.gsize, o.fsize, o.maxd, o.recursive ? "+" : "", o.maxr, o.recursive ? "+" : "", 1 << O.rpw);
  if (o.toobig && getenv("MISER16BIG")) { FILE *q = fopen((out + ".lst").c_str(), "w"); fputs(disasm(o).c_str(), q); fclose(q); }
  if (o.toobig) fatal("the program needs %zu instructions, the code memory holds %d (raise --pw, or try --compact)", o.code.size(), 1 << O.pw);
  if (o.maxd > 1 << O.spw) fatal("the data stack can reach %d entries, the core has %d (raise --spw)", o.maxd, 1 << O.spw);
  if (o.maxr > 1 << O.rpw) fatal("the return stack can reach %d entries, the core has %d (raise --rpw)", o.maxr, 1 << O.rpw);
  if (o.recursive) warn("recursive functions: stack use depends on the recursion depth and is not checked");
  auto wr = [&](const string &n, const vector<u16> &v) { FILE *f = fopen(n.c_str(), "w"); if (!f) fatal("cannot write %s", n.c_str()); for (u16 x : v) fprintf(f, "%04x\n", x); fclose(f); };
  wr(out + ".hex", o.code); wr(out + ".data.hex", o.data);
  if (FILE *f = fopen((out + ".lst").c_str(), "w")) { fputs(disasm(o).c_str(), f); fprintf(f, "\n# data\n"); for (auto &v : o.vars) fprintf(f, "# %5d %4d  %s\n", std::get<0>(v), std::get<1>(v), std::get<2>(v).c_str()); fclose(f); }
  if (run) {
    SimResult r = simulate(o, maxc, true);
    if (!profout.empty()) {
      std::ofstream pf(profout);
      if (!pf) fatal("cannot write %s", profout.c_str());
      map<string, pair<long, long>> pc;
      string cur = "main";
      size_t li = 0;
      for (size_t a = 0; a < o.code.size(); ++a) {
        while (li < o.labels.size() && o.labels[li].first <= (int)a) {
          const string &name = o.labels[li++].second;
          if (!(name[0] == 'L' && isdigit((unsigned char)name[1]))) {
            cur = name;
            pc[cur].second += r.prof[a];
          } else if (getenv("MISER16PROF") && r.prof[a] > r.cycles / 200)
            printf("  %-28s %-8s %ld\n", cur.c_str(), name.c_str(), r.prof[a]);
        }
        pc[cur].first += r.prof[a];
      }
      for (auto &q : pc) if (q.second.first)
        pf << q.first << ' ' << q.second.first << ' ' << q.second.second << '\n';
      if (O.maxsw) {
        pf << site_header << '\n';
        for (size_t a = 0; a < o.code.size(); ++a) pf << o.code[a] << ' ' << r.prof[a] << '\n';
      }
      pf.close();
      if (!pf) fatal("cannot write %s", profout.c_str());
    }
    printf("%s%s after %ld cycles, T = %d\n", r.halted ? "halted" : "stopped", r.error.empty() ? "" : (": " + r.error).c_str(), r.cycles, sx16(r.T));
    return r.halted ? 0 : 3;
  }
  return 0;
}
