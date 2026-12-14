# Native builds and tests (g++). The same C++ suites also build to WebAssembly (build.sh) and run in Chromium (tests/driver).
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -pthread
ENGINE = src/meaning.cpp src/syncode.cpp src/formats.cpp src/reason_syn.h src/reason.cpp src/golden.cpp src/synlang.cpp src/actor.cpp src/record.cpp src/crypto.cpp src/qpu.cpp src/qreason.cpp src/qpipe.cpp src/engine.cpp src/progcore.cpp src/synaptic.cpp src/prose.cpp src/stream.cpp src/image.cpp src/sketch.cpp
.PHONY: native test bench store-test cli browser-test page-test fineweb-cache fineweb-xl-cache xl-test site suites check
native: build/meaning
# The reasoner's decisions are written in .syn (src/reason.syn) and built in as a C++ raw string; the header is checked in, so
# a build without make (build.sh) has it too, and tests/qreason_test.cpp checks it matches the source.
src/reason_syn.h: src/reason.syn
	{ printf '// Written by make from src/reason.syn: edit that file, not this one.\nR"SYN('; cat $<; printf ')SYN"\n'; } > $@
build/meaning: $(ENGINE)
	mkdir -p build && $(CXX) $(CXXFLAGS) -DMEANING_MAIN src/meaning.cpp -o $@
build/run: $(ENGINE) tests/run.cpp tests/check.hpp tests/analyzer_test.cpp tests/reason_test.cpp tests/golden_test.cpp tests/corpus_test.cpp tests/record_qpu_test.cpp tests/qreason_test.cpp tests/qpipe_test.cpp tests/engine_test.cpp tests/synaptic_test.cpp tests/large_test.cpp tests/stream_test.cpp tests/synlang_test.cpp tests/docs.hpp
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
# FINEWEB_LARGE_URL, change the key in .github/actions/fineweb/action.yml too).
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
# The very large sample (1 GiB of text) for the scale test: the largest documents of sample-10BT first (the datasets server's
# filter, ordered by token_count, 100 a request), into .cache/fineweb-xl as page-00000.json, page-00001.json... until their text
# holds FINEWEB_XL_BYTES. Each page is kept only when fineweb --check accepts it, and a page already there is not downloaded
# again, so an interrupted download resumes where it stopped; a failed request is retried 8 times (the server answers 503
# while it loads its index), then the target fails (and is resumed next time). Never part of a docker build's context: xl-test reads it where it is (1 GiB is far past what the suites,
# the store and the page run on). HF_TOKEN, if set, is sent only to huggingface.co.
FINEWEB_XL_URL = https://datasets-server.huggingface.co/filter?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&where=%22token_count%22%3E%3D1000&orderby=%22token_count%22%20DESC&length=100
FINEWEB_XL = .cache/fineweb-xl
FINEWEB_XL_BYTES ?= 1073741824
fineweb-xl-cache: build/fineweb
	@mkdir -p $(FINEWEB_XL); total=0; docs=0; n=0; \
	while [ $$total -lt $(FINEWEB_XL_BYTES) ]; do \
	  f=$(FINEWEB_XL)/page-$$(printf %05d $$n).json; \
	  if [ ! -s $$f ]; then \
	    ok=; for t in 1 2 3 4 5 6 7 8; do \
	      if curl -sSf --max-time 300 $${HF_TOKEN:+-H "Authorization: Bearer $$HF_TOKEN"} -o $$f.part '$(FINEWEB_XL_URL)&offset='$$((n * 100)) && \
	        build/fineweb --check < $$f.part; then mv $$f.part $$f; ok=1; break; fi; \
	      rm -f $$f.part; sleep $$((t * 15)); \
	    done; \
	    if [ -z "$$ok" ]; then echo "fineweb-xl: page $$n failed after 8 tries ($$total bytes so far; resumed next time)"; exit 1; fi; \
	  fi; \
	  set -- $$(build/fineweb --bytes < $$f); docs=$$((docs + $$1)); total=$$((total + $$2)); n=$$((n + 1)); \
	  if [ $$((n % 20)) -eq 0 ]; then echo "fineweb-xl: $$n pages, $$docs documents, $$total bytes"; fi; \
	done; echo "fineweb-xl: $$n pages, $$docs documents, $$total bytes of text in $(FINEWEB_XL)"
# The scale test (tests/xl.cpp) over that sample, page by page: see the file. FINEWEB_XL_PAGES=N stops after N pages.
build/xl: $(ENGINE) tests/xl.cpp tests/check.hpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/xl.cpp -o $@
# The answer quality of a 1/1000 program over pages of that sample (tests/quality.cpp): build/quality --out P.synprog PAGE.json...
build/quality: $(ENGINE) tests/quality.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/quality.cpp -o $@
xl-test: build/xl
	build/xl $(FINEWEB_XL) $(if $(FINEWEB_XL_PAGES),--pages $(FINEWEB_XL_PAGES))
# Docker builds with cached layers (the site; the wasm suites with their native digests), given the cached sample when there is one.
DOCKER_FINEWEB = $$([ -s $(FINEWEB) ] && echo --build-context fineweb=.cache/fineweb)
site: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target site --build-arg BUILD_ID=local -o _site .
suites: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target browser-tests --build-arg BUILD_ID=local -o _suites .
# What CI's jobs build, here: the store suite, the native suites with every wasm suite (and their digests), and the site with
# the driver. The site target alone runs no suite.
check: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target store-tests -o _check/store .
	docker build $(DOCKER_FINEWEB) --target browser-tests -o _check/suites .
	docker build $(DOCKER_FINEWEB) --target site-kit --build-arg BUILD_ID=local -o _check/site-kit .
test: native build/run
	build/run
bench: build/bench
	build/bench $(DOCS)
build/store: $(ENGINE) src/store.cpp src/cli.cpp tests/store_test.cpp tests/check.hpp tests/docs.hpp
	mkdir -p build && $(CXX) $(CXXFLAGS) tests/store_test.cpp -Wl,--wrap=rename -o $@
store-test: build/store
	build/store
# meaning-cli: the store and reasoner from a shell (src/cli.cpp): the store is a directory of .synprog meaning programs, one per branch.
cli: build/meaning-cli
build/meaning-cli: $(ENGINE) src/store.cpp src/cli.cpp
	mkdir -p build && $(CXX) $(CXXFLAGS) src/cli.cpp -Wl,--wrap=rename -o $@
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
