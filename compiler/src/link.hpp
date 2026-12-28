#pragma once
#include "cg.hpp"
struct Item { int label = -1; MI mi{MI_ALU}; Sym *fn = nullptr; int tab = -1; bool pin = false; int depth = 0; bool hot = false; double w = 1; };   // w: how often it runs, estimated
struct Output {
  vector<u16> code, data; vector<pair<int, string>> labels;
  vector<std::tuple<int, int, string>> vars; vector<std::tuple<string, int, int, string>> funcs;
  vector<Func *> deepd, deepr;               // the call chains that need the most stack
  int gsize = 0, fsize = 0, dused = 0, dfree = 0, maxd = 0, maxr = 0, softstack = -1; bool recursive = false, toobig = false;
};
void link(vector<CFunc> &funcs, Output &out, const vector<long> &hits = {}, int max_words = 0);
string disasm(const Output &o);
struct SimResult { vector<long> prof; long cycles = 0; bool halted = false; string error; vector<pair<int, int>> io; int T = 0; };
SimResult simulate(const Output &o, long maxcyc, bool echo);
