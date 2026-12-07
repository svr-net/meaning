# Native builds and tests (g++). The same C++ suites also build to WebAssembly (build.sh) and run in Chromium (tests/driver).
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -pthread
ENGINE = src/meaning.cpp src/formats.cpp src/reason.cpp src/golden.cpp src/actor.cpp src/capsule.cpp src/qpu.cpp
.PHONY: native test bench store-test cli browser-test page-test
# The store suite links libgit2 built natively (the Dockerfile's options, without emscripten): LIBGIT2 is its install prefix.
LIBGIT2 ?= /opt/libgit2
native: build/meaning
build/meaning: $(ENGINE)
	mkdir -p build && $(CXX) $(CXXFLAGS) -DMEANING_MAIN src/meaning.cpp -o $@
build/run: $(ENGINE) tests/run.cpp tests/check.hpp tests/analyzer_test.cpp tests/reason_test.cpp tests/golden_test.cpp tests/corpus_test.cpp tests/capsule_qpu_test.cpp tests/docs.hpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/run.cpp -o $@
build/bench: $(ENGINE) tests/bench.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/bench.cpp -o $@
build/fineweb: $(ENGINE) tests/fineweb.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/fineweb.cpp -o $@
test: native build/run
	build/run
bench: build/bench
	build/bench $(DOCS)
build/store: $(ENGINE) src/store.cpp src/cli.cpp tests/store_test.cpp tests/check.hpp tests/docs.hpp
	mkdir -p build && $(CXX) $(CXXFLAGS) -I$(LIBGIT2)/include tests/store_test.cpp $(LIBGIT2)/lib/libgit2.a -Wl,--wrap=rename -o $@
store-test: build/store
	build/store
# meaning-cli: the store and reasoner from a shell (src/cli.cpp), on a plain git directory; snapshots move knowledge to and from the page.
cli: build/meaning-cli
build/meaning-cli: $(ENGINE) src/store.cpp src/cli.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) -I$(LIBGIT2)/include src/cli.cpp $(LIBGIT2)/lib/libgit2.a -Wl,--wrap=rename -o $@
# Chromium from C++ (tests/driver.cpp; no Node). browser-test runs the wasm suites (./build.sh tests) threaded and single-threaded
# and checks that they print the native digests; page-test runs the page test against SITE (a site directory or a URL).
build/driver: $(ENGINE) tests/driver.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/driver.cpp -o $@
browser-test: build/driver build/run build/bench
	build/run > build/native-run.txt
	build/bench 200 > build/native-bench.txt
	build/driver run build/wasm m=run --digests build/native-run.txt
	build/driver run build/wasm m=run-st --digests build/native-run.txt
	build/driver run build/wasm 'm=bench&a=200' --digests build/native-bench.txt
	build/driver run build/wasm 'm=bench-st&a=200' --digests build/native-bench.txt
SITE ?= _site
page-test: build/driver
	build/driver page $(SITE)
