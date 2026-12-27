ROOT := ../..
.DEFAULT_GOAL := hello
COMPILER := $(ROOT)/compiler
RTL := $(ROOT)/miser16cpu.v $(ROOT)/rtl/miser16cpu_soc.v miser16cpu_example.v
OUT := $(ROOT)/build/uart
DIV ?= 8
IO_WAIT := 1
LOADER := 0

.PHONY: hello poll loader test compiler

# The firmware and the hardware must agree on who waits for the transmitter.
poll: IO_WAIT := 0
loader: LOADER := 1

hello poll loader: compiler
	mkdir -p $(OUT)/$@
	$(COMPILER)/miser16cc -I $(COMPILER)/examples $(if $(filter 1,$(IO_WAIT)),-DUART_WAITS) \
		hello.c -o $(OUT)/$@/hello
	@# Pad the code image to the full 512-word instruction RAM.
	awk '{print} END {for (i = NR; i < 512; i++) print "0000"}' $(OUT)/$@/hello.hex > $(OUT)/$@/code.hex
	iverilog -g2012 -s uart_tb -Puart_tb.DIV=$(DIV) -Puart_tb.IO_WAIT=$(IO_WAIT) -Puart_tb.LOADER=$(LOADER) \
		-o $(OUT)/$@/sim $(RTL) uart_tb.sv
	cd $(OUT)/$@ && vvp sim $(if $(filter 1,$(VCD)),+vcd)

test: hello poll loader

compiler:
	$(MAKE) -C $(COMPILER)
