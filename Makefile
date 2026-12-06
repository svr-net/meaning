NODE ?= node
.PHONY: test native
native:
	mkdir -p build && g++ -std=c++17 -O2 -Wall -pthread -DMEANING_MAIN src/meaning.cpp -o build/meaning
test: native
	$(NODE) tests/test.mjs
	$(NODE) tests/reason.mjs
	$(NODE) tests/golden.mjs
	$(NODE) tests/e2e.mjs
