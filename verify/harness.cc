// Clock the CXXRTL core once for each row of a job from fuzz.py.
// The header gives the cycle count and IO_WAIT. Code and data images follow
// in address order, then one row per cycle: reset, ready, read data, collision data.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <vector>
#include "core.cc"

int main(int argc, char **argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: harness job.txt\n");
    return 2;
  }
  std::ifstream job(argv[1]);
  long cycles;
  bool wait_enabled;
  if (!(job >> cycles >> wait_enabled) || cycles <= 0) {
    std::fprintf(stderr, "Cannot read job header from %s\n", argv[1]);
    return 2;
  }

  cxxrtl_design::p_miser16cpu top;
  std::vector<uint16_t> code(1u << top.p_i__addr.bits);
  std::vector<uint16_t> data(1u << top.p_m__addr.bits);
  job >> std::hex;
  for (auto &word : code)
    job >> word;
  for (auto &word : data)
    job >> word;
  if (!job) {
    std::fprintf(stderr, "Invalid memory image\n");
    return 2;
  }

  uint16_t instruction = 0, stack_read = 0, memory_read = 0;
  long collisions = 0;
  for (long tick = 0; tick < cycles; ++tick) {
    bool reset, ready;
    uint16_t read_data, collision_data;
    if (!(job >> reset >> ready >> read_data >> collision_data)) {
      std::fprintf(stderr, "Invalid inputs for cycle %ld\n", tick);
      return 2;
    }

    // Drive inputs before sampling the requests for the upcoming edge.
    top.p_rst.set<bool>(reset);
    top.p_io__ready.set<bool>(ready);
    top.p_io__rdata.set<uint16_t>(read_data);
    top.p_i__data.set<uint16_t>(instruction);
    top.p_s__rdata.set<uint16_t>(stack_read);
    top.p_m__rdata.set<uint16_t>(memory_read);
    top.p_clk.set<bool>(false);
    top.step();

    const unsigned next_pc = top.p_i__addr.get<uint32_t>();
    const unsigned stack_addr = top.p_s__addr.get<uint32_t>();
    const unsigned memory_addr = top.p_m__addr.get<uint32_t>();
    const unsigned stack_word = top.p_s__wdata.get<uint32_t>();
    const unsigned memory_word = top.p_m__wdata.get<uint32_t>();
    const bool stack_write = top.p_s__we.get<bool>();
    const bool memory_write = top.p_m__we.get<bool>();
    const bool accepted = ready || !wait_enabled;
    const bool io_write = top.p_io__we.get<bool>() && accepted;
    const bool io_read = top.p_io__re.get<bool>() && accepted;
    const unsigned io_addr = top.p_io__addr.get<uint32_t>();
    const unsigned io_word = top.p_io__wdata.get<uint32_t>();

    top.p_clk.set<bool>(true);
    top.step();

    // Synchronous, write-first memory on each port. Cross-port collisions
    // leave the other port's read undefined, or the word itself on two writes.
    instruction = code[next_pc];
    if (stack_write)
      data[stack_addr] = stack_word;
    if (memory_write)
      data[memory_addr] = memory_word;
    stack_read = stack_write ? stack_word : data[stack_addr];
    memory_read = memory_write ? memory_word : data[memory_addr];
    if (stack_addr == memory_addr && (stack_write || memory_write)) {
      ++collisions;
      if (stack_write && memory_write)
        data[stack_addr] = collision_data;
      if (!stack_write)
        stack_read = collision_data;
      if (!memory_write)
        memory_read = collision_data;
    }

    // Registers after this edge, followed by writes and completed I/O at it.
    std::printf("%ld %d %u %u %u %u %u %u |", tick, reset, top.p_pc.get<uint32_t>(),
                top.p_T.get<uint32_t>(), top.p_sp.get<uint32_t>(), top.p_rsp.get<uint32_t>(),
                top.p_A.get<uint32_t>(), top.p_C.get<uint32_t>());
    if (stack_write)
      std::printf(" %u=%u", stack_addr, stack_word);
    if (memory_write)
      std::printf(" %u=%u", memory_addr, memory_word);
    std::printf(" |");
    // A pending read and the next store can complete on the same edge.
    // List the read first, as the reference model does for that cycle.
    if (io_read)
      std::printf(" r%u", io_addr);
    if (io_write)
      std::printf(" w%u=%u", io_addr, io_word);
    std::printf("\n");
  }
  std::fprintf(stderr, "collisions %ld\n", collisions);
}
