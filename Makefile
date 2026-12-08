# Native builds and tests (g++). The same C++ suites also build to WebAssembly (build.sh) and run in Chromium (tests/driver).
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -pthread
ENGINE = src/meaning.cpp src/formats.cpp src/reason.cpp src/golden.cpp src/actor.cpp src/capsule.cpp src/qpu.cpp src/qreason.cpp src/qpipe.cpp src/engine.cpp src/mmprog.cpp src/synaptic.cpp
.PHONY: native test bench store-test cli browser-test page-test fineweb-cache site suites
# The store suite links libgit2 built natively (the Dockerfile's options, without emscripten): LIBGIT2 is its install prefix.
LIBGIT2 ?= /opt/libgit2
native: build/meaning
build/meaning: $(ENGINE)
	mkdir -p build && $(CXX) $(CXXFLAGS) -DMEANING_MAIN src/meaning.cpp -o $@
build/run: $(ENGINE) tests/run.cpp tests/check.hpp tests/analyzer_test.cpp tests/reason_test.cpp tests/golden_test.cpp tests/corpus_test.cpp tests/capsule_qpu_test.cpp tests/qreason_test.cpp tests/qpipe_test.cpp tests/engine_test.cpp tests/mmprog_test.cpp tests/synaptic_test.cpp tests/large_test.cpp tests/docs.hpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/run.cpp -o $@
build/bench: $(ENGINE) tests/bench.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/bench.cpp -o $@
build/fineweb: $(ENGINE) tests/fineweb.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/fineweb.cpp -o $@
# The FineWeb-Edu samples are downloaded once, into .cache/fineweb (git-ignored), and reused from then on: by the native suites
# (tests/data/fineweb-edu and tests/data/fineweb-edu-large are written from them), by every docker build (site and suites pass
# the directory as the Dockerfile's fineweb stage) and by CI (which keeps it in the Actions cache). rows.json is 20 documents
# from the start of sample-10BT (a few KB each); large.json the first 8 of 8,000 tokens or more (30-110 KB each), the long
# documents the suites, the store, the CLI and the page test also run on. fineweb-cache downloads only a file that is missing,
# and keeps a download only when it is a datasets-server answer with documents (fineweb --check): a failure leaves no file, so
# it is never cached and is retried next time (builds meanwhile use the built-in documents, and skip the long-document checks).
# HF_TOKEN, if set, is sent only to huggingface.co. To fetch them again, delete .cache/fineweb (and with a new FINEWEB_URL or
# FINEWEB_LARGE_URL, change the key in .github/workflows/pages.yml too).
FINEWEB_URL = https://datasets-server.huggingface.co/rows?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&offset=0&length=20
FINEWEB_LARGE_URL = https://datasets-server.huggingface.co/filter?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&where=%22token_count%22%3E%3D8000&offset=0&length=8
FINEWEB = .cache/fineweb/rows.json
FINEWEB_LARGE = .cache/fineweb/large.json
fineweb-cache: build/fineweb
	@mkdir -p .cache/fineweb; \
	if [ -s $(FINEWEB) ]; then echo "fineweb: reusing $(FINEWEB)"; \
	elif curl -sSf --max-time 120 $${HF_TOKEN:+-H "Authorization: Bearer $$HF_TOKEN"} -o $(FINEWEB).part '$(FINEWEB_URL)' && \
	  build/fineweb --check < $(FINEWEB).part; then mv $(FINEWEB).part $(FINEWEB) && echo "fineweb: downloaded $(FINEWEB); reused from now on"; \
	else rm -f $(FINEWEB).part; echo "fineweb: no sample (download failed; retried next time): builds use the built-in documents"; fi; \
	if [ -s $(FINEWEB) ]; then build/fineweb tests/data/fineweb-edu < $(FINEWEB); fi; \
	if [ -s $(FINEWEB_LARGE) ]; then echo "fineweb: reusing $(FINEWEB_LARGE)"; \
	elif curl -sSf --max-time 180 $${HF_TOKEN:+-H "Authorization: Bearer $$HF_TOKEN"} -o $(FINEWEB_LARGE).part '$(FINEWEB_LARGE_URL)' && \
	  build/fineweb --check < $(FINEWEB_LARGE).part; then mv $(FINEWEB_LARGE).part $(FINEWEB_LARGE) && echo "fineweb: downloaded $(FINEWEB_LARGE); reused from now on"; \
	else rm -f $(FINEWEB_LARGE).part; echo "fineweb: no long documents (download failed; retried next time): their checks are skipped"; fi; \
	if [ -s $(FINEWEB_LARGE) ]; then build/fineweb tests/data/fineweb-edu-large < $(FINEWEB_LARGE); fi
# Docker builds with cached layers (the site; the wasm suites with their native digests), given the cached sample when there is one.
DOCKER_FINEWEB = $$([ -s $(FINEWEB) ] && echo --build-context fineweb=.cache/fineweb)
site: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target site --build-arg BUILD_ID=local -o _site .
suites: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target browser-tests --build-arg BUILD_ID=local -o _suites .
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
