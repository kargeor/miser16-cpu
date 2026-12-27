VERIBLE ?= verible-verilog-format
RTL := miser16cpu.v rtl/miser16cpu_soc.v
PYTHON ?= python3

.PHONY: help synth format format-check

help:
	@echo "make synth         Build the UART SoC and report MachXO2 resources and timing"
	@echo "make format        Format the CPU and optional memory wrapper"
	@echo "make format-check  Check formatting without writing files"

synth:
	@# A failed firmware build must not leave a previous run's reports in place.
	@$(RM) $(addprefix build/synth/,summary.md stats.json mapped.json report.json yosys.log nextpnr.log)
	$(MAKE) -C examples/uart firmware
	$(PYTHON) fpga/machxo2/synth.py

format:
	$(VERIBLE) --flagfile=.rules.verible_format --inplace $(RTL)

format-check:
	@for file in $(RTL); do \
		$(VERIBLE) --flagfile=.rules.verible_format --verify "$$file" || exit 1; \
	done
