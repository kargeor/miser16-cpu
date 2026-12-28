VERIBLE ?= verible-verilog-format
RTL := miser16cpu.v rtl/miser16cpu_soc.v
PYTHON ?= python3
MACHXO2 := fpga/machxo2
BOARD_TEST := build/test-board
MAPPING ?= area

.PHONY: help run synth bitstream test-board swapcase compare compare-area compare-ci compare-artix7 coremark coremark-profile format format-check

help:
	@echo "make run C=file.c        Run C on the Verilog SoC (defaults to Hello from C)"
	@echo "make bitstream C=file.c  Build a MachXO2 SRAM image (defaults to case swap)"
	@echo "                         Both accept PW and AW for code and data address bits (default 9)"
	@echo "make synth               Report MachXO2 resources and timing for Hello World"
	@echo "make test-board          Simulate the three-pin case swap with Icarus Verilog"
	@echo "make compare             Compare six MachXO2 configurations and time three C workloads"
	@echo "make compare-area        Run the same area and timing builds without a C toolchain"
	@echo "                         MAPPING=area (default), stock, abc or short"
	@echo "make compare-ci          Check MachXO2, Artix-7 synthesis and C cycles with YoWASP"
	@echo "make compare-artix7      Compare both local Yosys builds on Cmod A7-35T, route in offline Docker"
	@echo "make coremark            Run both CoreMark seed sets and build profiles in Verilator"
	@echo "make coremark-profile    Compare Miser builds with and without profile-guided inlining"
	@echo "make format              Format the CPU and optional memory wrapper"
	@echo "make format-check        Check formatting without writing files"

run bitstream: export PW ?= 9
run bitstream: export AW ?= 9
run: export C ?= compiler/examples/hello.c
run:
	@$(PYTHON) tools/run_c.py --pw="$$PW" --aw="$$AW" -- "$$C"

compare compare-area:
	@$(PYTHON) bench/machxo2.py --mapping "$(MAPPING)" $(if $(filter compare-area,$@),--area-only)

compare-ci:
	@$(PYTHON) bench/ci.py

coremark:
	@$(PYTHON) bench/coremark.py

coremark-profile:
	@$(PYTHON) bench/coremark.py --profile-guided

compare-artix7:
	@$(PYTHON) bench/artix7.py

synth:
	@# A failed firmware build must not leave a previous run's reports in place.
	@$(RM) $(addprefix build/synth/,summary.md stats.json mapped.json report.json yosys.log nextpnr.log)
	$(MAKE) -C examples/uart firmware
	$(PYTHON) fpga/machxo2/synth.py

bitstream: export C ?= $(MACHXO2)/swapcase.c
bitstream:
	@$(PYTHON) $(MACHXO2)/synth.py --bitstream="$$C" --pw="$$PW" --aw="$$AW"

# The board test always checks the case-swap protocol, even during a custom build.
swapcase:
	$(PYTHON) tools/firmware.py $(MACHXO2)/swapcase.c $(BOARD_TEST)

test-board: swapcase
	iverilog -g2012 -s minimal_tb -o $(BOARD_TEST)/sim $(RTL) examples/uart/miser16cpu_example.v \
		$(MACHXO2)/minimal.v $(MACHXO2)/minimal_tb.sv
	vvp $(BOARD_TEST)/sim

format:
	$(VERIBLE) --flagfile=.rules.verible_format --inplace $(RTL)

format-check:
	@for file in $(RTL); do \
		$(VERIBLE) --flagfile=.rules.verible_format --verify "$$file" || exit 1; \
	done
