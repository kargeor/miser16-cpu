// Run one image in its own directory. The port reads the RTL clock
// counter, so time spent compiling or simulating never enters the score.
#include "Vsim.h"
#include "verilated.h"
#include <cstdio>

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    Vsim cpu;
    auto tick = [&]() {
        cpu.clk = 0;
        cpu.eval();
        cpu.clk = 1;
        cpu.eval();
    };
    cpu.rst = 1;
    for (int edge = 0; edge < 20; ++edge) tick();
    cpu.rst = 0;
    while (!cpu.halted && cpu.cycles < 300000000 && !Verilated::gotFinish()) tick();
    cpu.final();
    if (!cpu.halted) {
        std::fprintf(stderr, "No program exit after %u cycles\n", cpu.cycles);
        return 1;
    }
    std::printf("\nHALT cycles=%u status=%u\n", cpu.cycles, cpu.status);
    return cpu.status == 0 ? 0 : 1;
}
