NODE ?= node
.PHONY: test native store
native:
	mkdir -p build && g++ -std=c++17 -Wall -DMEANING_MAIN src/meaning.cpp -o build/meaning
store:
	mkdir -p build && g++ -std=c++17 -Wall src/store.cpp $$(pkg-config --cflags --libs libgit2) -o build/meaning-store
test: native store
	$(NODE) tests/test.mjs
	$(NODE) tests/e2e.mjs
