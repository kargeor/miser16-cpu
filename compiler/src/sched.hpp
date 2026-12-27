// miser16cc: straight-line code generation for the two-stack machine by beam search.
#pragma once
#include "ir.hpp"
typedef uint8_t u8; typedef uint16_t u16; typedef uint64_t u64; typedef uint32_t u32;

// One machine instruction before layout.
enum MIKind : u8 { MI_ALU, MI_LIT, MI_CALL, MI_JMP, MI_JZ, MI_JNA, MI_JSYM /* jmp to a function */ };
struct MI {
  MIKind k; u16 enc = 0;      // ALU encoding
  int val = 0;                // LIT value or offset from sym; branch target block
  Sym *sym = nullptr;
  bool operator==(const MI &o) const { return k == o.k && enc == o.enc && val == o.val && sym == o.sym; }
  bool operator<(const MI &o) const { return std::tie(k, enc, val, sym) < std::tie(o.k, o.enc, o.val, o.sym); }
};
static const u16 E_ALU = 0x4000;
static inline u16 aluenc(int ss, int lll, int dd, int s = 0, int l = 0, int p = 0, int n = 0, int a = 0, int r = 0) {
  return E_ALU | ss << 11 | lll << 8 | r << 7 | dd << 5 | s << 4 | l << 3 | p << 2 | n << 1 | a;
}
int litwords(int v);          // 1..3

const int MAXV = 250, MAXN = 126;
const u8 NOV = 255;

struct SVal {                 // a value of the block
  bool konst = false;         // can be made anywhere: literal, global or function address
  int cval = 0; Sym *sym = nullptr;
  int words = 1;
  int homeaddr = -1;          // value id of the address constant of its memory home, if it can be reloaded
  int homestore = -1;         // node that must be done before the home holds it (-1: from the start)
  int homekill = -1;          // node after which the home holds something else (-1: never)
  int base = -1, off = 0;     // address decomposition: base value + off
  bool virt = false;          // lives in A only, never on a stack
};
struct SNode {
  Op op = O_NOP;              // O_STORE also used for home stores
  vector<int> a;              // STORE: a[0] address, a[1] value
  int res = -1, res2 = -1;
  Sym *sym = nullptr; int nres = 0;
  int carry = -1;             // ADDC/SUBC: node whose carry is needed
  bool comm = false, vol = false, setsC = false, ramload = false;
  u64 pred[2] = {0, 0};       // nodes that must come first
};
enum GoalKind { G_FREE, G_CLEAN, G_EXACT, G_RET, G_TAIL };
struct Problem {
  vector<SVal> v; vector<SNode> n;
  vector<int> D, R; int Aval = -1;          // entry state
  // exit
  GoalKind gk = G_FREE;
  int cond = -1;                            // value consumed from T by the final jz
  vector<int> need;                         // G_FREE: must be somewhere; G_CLEAN: multiset that must be all there is
  vector<int> gD, gR; int gA = -1;          // G_EXACT / G_RET / G_TAIL (gD = arguments)
  bool jna = false;                         // ends with jna: R must be readable
  int maxd = 14, maxr = 8;                  // stack items to use at most
  vector<int> mustR;                        // G_CLEAN: R must be exactly this
};
struct Solution {
  bool ok = false; double cost = 1e9;       // words, including the fold penalty of a return
  vector<MI> code;
  vector<int> D, R;                         // final layout (without cond)
  bool fold = false;                        // return can fold into the last instruction
  int maxd = 0, maxr = 0;
};
vector<Solution> solve(const Problem &p, int beam, int kbest, bool hard = false);
Solution naive(const Problem &p, Sym *scr);   // always possible without A, through memory
