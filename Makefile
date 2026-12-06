# Native builds and tests (g++). The same C++ suites also build to WebAssembly (build.sh) and run in Chromium (tests/driver).
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -pthread
ENGINE = src/meaning.cpp src/formats.cpp src/reason.cpp src/golden.cpp src/actor.cpp
.PHONY: native test bench
native: build/meaning
build/meaning: $(ENGINE)
	mkdir -p build && $(CXX) $(CXXFLAGS) -DMEANING_MAIN src/meaning.cpp -o $@
build/run: $(ENGINE) tests/run.cpp tests/check.hpp tests/analyzer_test.cpp tests/reason_test.cpp tests/golden_test.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/run.cpp -o $@
build/bench: $(ENGINE) tests/bench.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/bench.cpp -o $@
build/fineweb: $(ENGINE) tests/fineweb.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/fineweb.cpp -o $@
test: native build/run
	build/run
bench: build/bench
	build/bench $(DOCS)
