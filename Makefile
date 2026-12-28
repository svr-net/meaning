# Everything is built and tested by docker build, through the targets of the Dockerfile (the meaning engine is a Conforma
# program compiled by the Conforma compiler of the conforma/ submodule: git submodule update --init first).
#   make test        the engine's tests (tests/engine, tests/cli.sh), with the FineWeb-Edu samples when they are cached
#   make tools       the `meaning` executable and its grammar (en.grammar, en.words), into build/tools
#   make wasm-test   the WebAssembly library under Node.js
#   make site        the page, into _site
#   make quality     the quality gate (tests/quality): its report into build/quality/quality.md
#   make coverage    which lines of the engine its tests run, 95 of 100 at least: build/coverage/coverage.md
#   make check       all of them
.PHONY: test tools wasm-test site quality coverage check fineweb-cache

# The FineWeb-Edu samples, as the datasets server answers, downloaded once into .cache/fineweb (git-ignored) and reused from
# then on by every docker build (passed as the Dockerfile's fineweb stage) and by CI (which keeps them in the Actions cache).
# rows.json is 20 documents from the start of sample-10BT; large.json the first 8 of 8,000 tokens or more; larger.json the
# first 6 of 100,000 tokens or more (3 MB), which the quality gate reads whole (tests/quality/documents.txt). fineweb-cache
# downloads only a file that is missing, and keeps a download only when it holds rows with a text: a failure is tried five
# times more (the server may answer 500 for a while), then leaves no file, and builds pass over the checks that read it. HF_TOKEN,
# if set, is sent only to huggingface.co. With a new URL, change the key in .github/actions/fineweb/action.yml too.
FINEWEB_URL = https://datasets-server.huggingface.co/rows?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&offset=0&length=20
FINEWEB_LARGE_URL = https://datasets-server.huggingface.co/filter?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&where=%22token_count%22%3E%3D8000&offset=0&length=8
FINEWEB_LARGER_URL = https://datasets-server.huggingface.co/filter?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&where=%22token_count%22%3E%3D100000&offset=0&length=6
fineweb-cache:
	@mkdir -p .cache/fineweb; \
	for pair in "rows.json $(FINEWEB_URL)" "large.json $(FINEWEB_LARGE_URL)" "larger.json $(FINEWEB_LARGER_URL)"; do \
	  set -- $$pair; f=.cache/fineweb/$$1; \
	  if [ -s $$f ]; then echo "fineweb: reusing $$f"; continue; fi; \
	  if curl -sSf --retry 5 --retry-delay 15 --retry-all-errors --max-time 300 $${HF_TOKEN:+-H "Authorization: Bearer $$HF_TOKEN"} -o $$f.part "$$2" && grep -q '"text"' $$f.part; then \
	    mv $$f.part $$f && echo "fineweb: downloaded $$f; reused from now on"; \
	  else rm -f $$f.part; echo "fineweb: no $$f (download failed; retried next time)"; fi; \
	done

DOCKER_FINEWEB = $$([ -s .cache/fineweb/rows.json ] && echo --build-context fineweb=.cache/fineweb)
test: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target test -o build/test .
tools:
	docker build --target tools -o build/tools .
wasm-test:
	docker build --target wasm-test -o build/wasm-test .
site: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target site --build-arg BUILD_ID=local -o _site .
quality: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target quality -o build/quality .
coverage: fineweb-cache
	docker build $(DOCKER_FINEWEB) --target coverage -o build/coverage .
check: test wasm-test site quality coverage
