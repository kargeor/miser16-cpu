// miser16cc: intermediate representation. Every value is one 16-bit word; long is a pair of values.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>
using std::map; using std::pair; using std::set; using std::string; using std::vector;

enum Op : uint8_t {
  O_NOP, O_CONST, O_GADDR, O_FADDR, O_PARAM, O_PHI,
  O_ADD, O_SUB, O_ADDC, O_SUBC,             // ADDC/SUBC: third operand is the ADD/SUB whose carry they take
  O_AND, O_OR, O_XOR, O_NOT, O_SHR1, O_SAR1, O_LTS, O_LTU, O_EQZ, O_NEZ,
  O_MULLO, O_MULHI,                         // hardware multiply (option MUL)
  O_MUL, O_SHL, O_SHR, O_SAR,               // turned into the ones above or library calls by lower()
  O_LOAD, O_STORE, O_CALL, O_ICALL, O_RES,
  O_ASSUME,                                 // operand is known to be zero here (removed before code generation)
};
extern const char *opname[];

struct Func;
struct InitWord { uint16_t val = 0; struct Sym *sym = nullptr; };   // sym != 0: address of sym + val
struct Sym {
  string name;
  bool is_func = false, defined = false, is_static = false;
  int size = 0;
  vector<InitWord> init;    // empty: zero
  Func *owner = nullptr;    // frame variable of this function
  Func *fn = nullptr;       // body, when is_func
  int addr = -1;            // final data or code address
  bool used = false;
  bool lib = false;
  int io = 0;
};

struct Ins {
  Op op = O_NOP;
  vector<int> a;
  int imm = 0;              // CONST value (0..65535), GADDR offset, PARAM index, RES index, call result count
  Sym *sym = nullptr;
  bool vol = false, pure = false;
  uint8_t tc = 0;           // LOAD/STORE: kind of object by the aliasing rules (0 any, 1 16-bit, 2 32-bit, 3 pointer)
  int blk = -1;
};

enum TermKind { T_NONE, T_JMP, T_BR, T_RET, T_TABLE };
struct Term {
  TermKind k = T_NONE;
  int c = -1;               // condition: go to t when c != 0, else f. T_TABLE: index
  int t = -1, f = -1;
  vector<int> vals;         // return values
  vector<int> tbl;          // T_TABLE targets
};

struct Block {
  vector<int> phis, ins;
  Term term;
  vector<int> preds;
  bool dead = false;
  int depth = 0;            // loop depth
};

struct Func {
  string name;
  Sym *sym = nullptr;
  std::deque<Ins> v;       // references stay valid while instructions are added
  vector<Block> b;
  int nparam = 0, nret = 0;
  bool recursive = false, addr_taken = false, is_static = false, is_inline = false, lib = false, noinl = false;
  string asm_body; bool is_asm = false;
  vector<Sym *> frame;      // memory-resident locals
  int capd = 14, capr = 8;  // stack items this function may hold
  bool hot = false; int opt = 1; double lambda = 0.02; double count = 0;   // chosen per function; count: calls seen in a profile

  int add(int blk, Op op, vector<int> a = {}, int imm = 0, Sym *s = nullptr) {
    Ins i; i.op = op; i.a = std::move(a); i.imm = imm; i.sym = s; i.blk = blk;
    v.push_back(i);
    int id = (int)v.size() - 1;
    if (blk >= 0) (op == O_PHI ? b[blk].phis : b[blk].ins).push_back(id);
    return id;
  }
};

struct Options {
  bool has_a = true, has_carry = true, io_write = true, io_read = true, mul = false;
  int pw = 9, aw = 9, spw = 5, rpw = 5;
  int opt = 1;              // 0 fast compile, 1 size (default), 2 speed
  double lambda = 0.02;     // weight of one estimated cycle against one word of code
  int beam = 24, beam_final = 72;
  bool strict_alias = true, inlining = true, loops = true;
  bool verbose = false, dump = false, outline = true;
  int hotopt = 2; double hotcut = 0.005;    // with a profile: functions above this share of the cycles are built for speed
  int maxsw = 0;            // --compact: share code inside loops too
};
extern Options O;

struct Module {
  vector<std::unique_ptr<Func>> funcs;
  vector<std::unique_ptr<Sym>> syms;
  map<string, Sym *> byname;
  Sym *get(const string &n) {
    auto &s = byname[n];
    if (!s) { syms.emplace_back(new Sym); s = syms.back().get(); s->name = n; }
    return s;
  }
  std::mutex mu;
  Sym *fresh(const string &n) { std::lock_guard<std::mutex> g(mu); syms.emplace_back(new Sym); syms.back()->name = n; return syms.back().get(); }
};
extern Module M;

// lib.cpp: a call to the runtime library
Sym *libsym(const char *name);

// compact.cpp
void compact_calls(const vector<Func *> &work, Func *entry);

// opt.cpp
void optimize(Func &f);
void lower(Func &f);
void loopopt(Func &f);     // counters, rotation, strength reduction, threading
bool inline_call(Func &f, int v, Func &g);
int irsize(const Func &f);
static inline bool noalias(const Ins &x, const Ins &y) { return x.tc && y.tc && x.tc != y.tc && !x.vol && !y.vol; }
void cleanup(Func &f);
void dump(const Func &f, FILE *o = stderr);
void compute_preds(Func &f);
void set_depths(Func &f);
bool is_pure(const Ins &i);
[[noreturn]] void fatal(const char *fmt, ...);
void warn(const char *fmt, ...);
static inline int sx16(int v) { v &= 0xffff; return v >= 0x8000 ? v - 0x10000 : v; }
