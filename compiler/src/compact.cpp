// Whole-program size optimizations after loop and arithmetic lowering.
#include "ir.hpp"

// After loop narrowing, a callee can discard words that a caller
// just forwards from its own argument list. Repeat through the call
// graph while preserving the ABI of address-taken and assembly calls.
static void dead_args(const vector<Func *> &work, Func *entry) {
  for (;;) {
    map<Func *, vector<pair<Func *, Ins *>>> calls;
    for (Func *f : work)
      for (const Block &b : f->b)
        if (!b.dead)
          for (int id : b.ins) {
            Ins &i = f->v[id];
            if (i.op == O_CALL && i.sym->fn && !i.sym->lib && !i.sym->io && i.sym->fn != entry)
              calls[i.sym->fn].emplace_back(f, &i);
          }
    set<Func *> affected;
    for (Func *f : work) {
      auto &sites = calls[f];
      if (sites.empty() || f->lib) continue;
      if (std::any_of(sites.begin(), sites.end(),
                      [&](auto s) { return s.second->a.size() != (size_t)f->nparam; }))
        continue;
      vector<bool> used(f->nparam);
      for (const Block &b : f->b)
        if (!b.dead)
          for (int id : b.ins) {
            Ins &i = f->v[id];
            if (i.op == O_PARAM) used[i.imm] = true;
          }
      for (int k = f->nparam - 1; k >= 0; k--)
        if (!used[k]) {
          if (std::any_of(sites.begin(), sites.end(),
                          [&](auto q) { return q.first->v[q.second->a[k]].op != O_PARAM; }))
            continue;
          for (auto [parent, call] : sites) {
            affected.insert(parent);
            call->a.erase(call->a.begin() + k);
          }
          for (Ins &i : f->v)
            if (i.op == O_PARAM && i.imm > k) --i.imm;
          --f->nparam;
        }
    }
    if (affected.empty()) break;
    for (Func *f : work)
      if (affected.count(f)) optimize(*f);
  }
}

// Share two internal functions whose loops differ in just one basic block.
// A new argument selects the block. No runtime code generation or dispatch
// table. Require an identical control-flow graph and the same SSA operands
// everywhere else, including all the loop-carried values.
static bool combine(Func &left, const Func &right, const vector<Func *> &work) {
  if (left.nparam != right.nparam || left.nparam >= 14 || left.nret != right.nret ||
      left.b.size() != right.b.size() || left.b.size() < 4)
    return false;
  int body = -1, common = 0;
  map<int, int> ids;
  for (int j = 0; j < (int)left.b.size(); ++j) {
    const Block &a = left.b[j], &b = right.b[j];
    if (a.dead != b.dead) return false;
    if (a.dead) continue;
    if (a.preds != b.preds || a.term.k != b.term.k || a.term.t != b.term.t || a.term.f != b.term.f ||
        a.term.tbl != b.term.tbl || a.phis.size() != b.phis.size())
      return false;
    if (a.ins.size() != b.ins.size()) {
      if (body != -1 || j == 0 || a.term.k != T_JMP || !a.phis.empty()) return false;
      body = j;
      continue;
    }
    common += a.ins.size() + a.phis.size();
    for (size_t n = 0; n < a.ins.size(); ++n) ids[b.ins[n]] = a.ins[n];
    for (size_t n = 0; n < a.phis.size(); ++n) ids[b.phis[n]] = a.phis[n];
  }
  if (body < 0 || common < 15) return false;
  int join = left.b[body].term.t;
  if (join == body || left.b[join].preds.size() < 2) return false;
  auto &pred = left.b[join].preds;
  int edge = (int)(std::find(pred.begin(), pred.end(), body) - pred.begin());
  if (std::count(pred.begin(), pred.end(), body) != 1) return false;
  auto same = [&](int a, int b) {
    if (a < 0 || b < 0) return a == b;
    if (ids.count(b)) return ids.at(b) == a;
    const Ins &i = left.v[a], &k = right.v[b];
    return i.op == k.op && (i.op == O_CONST || i.op == O_GADDR || i.op == O_FADDR) && i.imm == k.imm &&
           i.sym == k.sym;
  };
  for (auto [b, a] : ids) {
    const Ins &i = left.v[a], &k = right.v[b];
    if (i.op != k.op || i.imm != k.imm || i.sym != k.sym || i.tc != k.tc || i.vol != k.vol ||
        i.pure != k.pure || i.a.size() != k.a.size())
      return false;
    if (i.op == O_PHI && (i.blk != k.blk || i.blk < 0 || i.a.size() != left.b[i.blk].preds.size()))
      return false;
    for (int j = 0; j < (int)i.a.size(); ++j) {
      if (i.op == O_PHI && i.blk == join && j == edge) continue;
      if (!same(i.a[j], k.a[j])) return false;
    }
  }
  for (size_t j = 0; j < left.b.size(); ++j)
    if (!left.b[j].dead) {
      const Term &a = left.b[j].term, &b = right.b[j].term;
      if (!same(a.c, b.c) || a.vals.size() != b.vals.size()) return false;
      for (size_t k = 0; k < a.vals.size(); ++k)
        if (!same(a.vals[k], b.vals[k])) return false;
    }
  // Only direct calls whose complete argument list we can rewrite are safe.
  for (Func *caller : work)
    for (const Block &block : caller->b)
      if (!block.dead)
        for (int v : block.ins) {
          const Ins &i = caller->v[v];
          if (i.op == O_CALL && (i.sym == left.sym || i.sym == right.sym) &&
              i.a.size() != (size_t)left.nparam)
            return false;
        }

  // Replace the differing block by a branch. Its two copies feed the
  // original join, with an extra input for every live phi at that join.
  int first = left.b.size(), second = first + 1;
  left.b.emplace_back();
  left.b.emplace_back();
  left.b[first] = left.b[body];
  left.b[first].preds = {body};
  for (int v : left.b[first].ins) left.v[v].blk = first;
  left.b[body].ins.clear();
  left.b[second].preds = {body};
  left.b[second].term = left.b[first].term;
  left.b[second].depth = left.b[first].depth;
  auto translate = [&](int a) {
    if (!ids.count(a)) {
      const Ins &i = right.v[a];
      if (i.op != O_CONST && i.op != O_GADDR && i.op != O_FADDR) fatal("unmatched operand");
      int v = left.add(-1, i.op, {}, i.imm, i.sym);
      ids[a] = v;
    }
    return ids.at(a);
  };
  for (int v : right.b[body].ins) {
    Ins i = right.v[v];
    i.blk = second;
    for (auto &a : i.a) a = translate(a);
    ids[v] = left.v.size();
    left.b[second].ins.push_back(left.v.size());
    left.v.push_back(i);
  }
  for (size_t k = 0; k < left.b[join].phis.size(); ++k) {
    auto &i = left.v[left.b[join].phis[k]];
    if (i.op == O_PHI) i.a.push_back(translate(right.v[right.b[join].phis[k]].a[edge]));
  }
  left.b[join].preds[edge] = first;
  left.b[join].preds.push_back(second);
  int flag = left.add(-1, O_PARAM, {}, left.nparam++);
  left.v[flag].blk = 0;
  left.b[0].ins.insert(left.b[0].ins.begin(), flag);
  Term &t = left.b[body].term;
  t.k = T_BR;
  t.t = first;
  t.f = second;
  t.c = flag;
  for (Func *f : work)
    for (auto &block : f->b)
      if (!block.dead)
        for (int v : block.ins) {
          Ins &i = f->v[v];
          if (i.op == O_CALL && (i.sym == left.sym || i.sym == right.sym)) {
            i.a.push_back(f->add(-1, O_CONST, {}, i.sym == left.sym));
            i.sym = left.sym;
          }
        }
  optimize(left);
  return true;
}

// Merging a caller and a callee would introduce recursion and invalidate
// the static frame layout. Follow calls through the runtime too, since a
// library routine can call a user-defined function such as putchar.
static bool calls_only_runtime(const Func &f, set<const Func *> &visited) {
  if (!visited.insert(&f).second) return true;
  for (const Block &block : f.b) {
    if (block.dead) continue;
    for (int id : block.ins) {
      const Ins &i = f.v[id];
      if (i.op == O_ICALL) return false;
      if (i.op != O_CALL) continue;
      const Func *callee = i.sym->fn;
      if (!i.sym->lib || (callee && (!callee->lib || !calls_only_runtime(*callee, visited)))) return false;
    }
  }
  return true;
}

void compact_calls(const vector<Func *> &work, Func *entry) {
  for (Func *f : work)
    if (f->is_asm) return;
  dead_args(work, entry);
  vector<Func *> candidates;
  for (Func *f : work) {
    if (f == entry || f->lib || f->sym->io || f->recursive || !f->frame.empty()) continue;
    set<const Func *> visited;
    if (calls_only_runtime(*f, visited)) candidates.push_back(f);
  }
  // Use each function in at most one pair.
  set<Func *> merged;
  for (size_t i = 0; i < candidates.size(); ++i) {
    Func *left = candidates[i];
    if (merged.count(left)) continue;
    for (size_t j = i + 1; j < candidates.size(); ++j) {
      Func *right = candidates[j];
      if (merged.count(right) || !combine(*left, *right, work)) continue;
      merged.insert(right);
      break;
    }
  }
}
