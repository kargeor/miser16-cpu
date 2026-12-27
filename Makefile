VERIBLE ?= verible-verilog-format
RTL := miser16cpu.v rtl/miser16cpu_soc.v
PYTHON ?= python3
MACHXO2 := fpga/machxo2
BOARD := build/bitstream

.PHONY: help run synth bitstream test-board swapcase clear-image format format-check

help:
	@echo "make run C=file.c  Run C on the Verilog SoC (defaults to Hello from C)"
	@echo "make synth         Build the UART SoC and report MachXO2 resources and timing"
	@echo "make bitstream     Build a three-pin MachXO2 SRAM image with the case-swap demo"
	@echo "make test-board    Simulate the three-pin design with Icarus Verilog"
	@echo "make format        Format the CPU and optional memory wrapper"
	@echo "make format-check  Check formatting without writing files"

run: export C ?= compiler/examples/hello.c
run:
	@$(PYTHON) tools/run_c.py "$$C"

synth:
	@# A failed firmware build must not leave a previous run's reports in place.
	@$(RM) $(addprefix build/synth/,summary.md stats.json mapped.json report.json yosys.log nextpnr.log)
	$(MAKE) -C examples/uart firmware
	$(PYTHON) fpga/machxo2/synth.py

swapcase:
	@mkdir -p $(BOARD)
	$(MAKE) -C compiler
	compiler/miser16cc -I compiler/examples -DUART_WAITS $(MACHXO2)/swapcase.c -o $(BOARD)/swapcase
	awk '{print} END {for (i = NR; i < 512; i++) print "0000"}' $(BOARD)/swapcase.hex > $(BOARD)/code.hex

clear-image:
	@$(RM) $(addprefix $(BOARD)/,swapcase.bit candidate.bit repacked.bit minimal.config decoded.config \
		routed.json mapped.json stats.json summary.md report.json pack.log yosys.log nextpnr.log)

bitstream: clear-image swapcase
	$(PYTHON) $(MACHXO2)/synth.py --bitstream

test-board: swapcase
	iverilog -g2012 -s minimal_tb -o $(BOARD)/sim $(RTL) examples/uart/miser16cpu_example.v \
		$(MACHXO2)/minimal.v $(MACHXO2)/minimal_tb.sv
	vvp $(BOARD)/sim

format:
	$(VERIBLE) --flagfile=.rules.verible_format --inplace $(RTL)

format-check:
	@for file in $(RTL); do \
		$(VERIBLE) --flagfile=.rules.verible_format --verify "$$file" || exit 1; \
	done
