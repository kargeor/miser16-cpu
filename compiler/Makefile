CC ?= cc
CXX ?= c++
PYTHON ?= python3
FE_C = $(addprefix fe/,hashmap.c parse.c preprocess.c strings.c tokenize.c type.c unicode.c)
FE = $(FE_C) fe/widcc.h fe/LICENSE-widcc
OBJ = $(patsubst fe/%.c,build/%.o,$(FE_C)) $(patsubst src/%.cpp,build/%.o,$(wildcard src/*.cpp))
miser16cc: $(OBJ)
	$(CXX) -O2 -pthread -o $@ $(OBJ)

# Verify the front end once per build, even under make -j. An order-only
# prerequisite keeps a successful cache check from recompiling everything.
$(FE): | frontend
.PHONY: frontend test clean
frontend:
	$(PYTHON) tools/fetch_frontend.py

test: miser16cc
	sh test/c/run.sh

build/%.o: fe/%.c fe/widcc.h
	@mkdir -p build
	$(CC) -std=c11 -O1 -w -c $< -o $@
# Keep the scheduler's rounding independent of host CPU instruction support.
# It requests single-rounding multiply-adds explicitly where needed.
build/%.o: src/%.cpp $(wildcard src/*.hpp src/*.inc) fe/widcc.h Makefile
	@mkdir -p build
	$(CXX) -std=c++17 -O2 -ffp-contract=off -pthread -w -c $< -o $@
clean:
	rm -rf build miser16cc
