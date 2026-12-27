#pragma once
#include "sched.hpp"
enum EndKind : u8 { E_NONE, E_JMP, E_JZ, E_JNA, E_TABLE };   // E_JZ/E_JNA: jump to t, else go to f
struct CBlock {
  int id = 0; vector<MI> code; EndKind end = E_NONE; int t = -1, f = -1; vector<int> tbl; int depth = 0;
};
struct CFunc {
  Func *f = nullptr; vector<CBlock> b; double cost = 1e18; int words = 0; bool ok = false;
  int maxd = 0, maxr = 0;                                 // own stack use, without calls
  vector<std::tuple<Sym *, int, int>> calls;              // callee, data depth below the arguments, R depth
  vector<Sym *> homes;
  string note;
};
CFunc codegen(Func &f);
extern Sym *const ICALLEE;
