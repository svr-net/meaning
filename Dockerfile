# syntax=docker/dockerfile:1@sha256:572cebbc2b15e6f84c077742952674889cb63cd5e9b80abdffcbe587b6f19183
# Layers are ordered from least to most frequently changed so rebuilds reuse the cache.
# Inputs are pinned: the Dockerfile frontend (above) and the base image by digest, and nothing is installed
# from package mirrors, so a rebuild cannot pick up different upstream content. To upgrade one, change its tag and pin together.
# (The optional FineWeb-Edu sample is not fetched here: it is downloaded once, outside the build, and passed in; see the fineweb stage.)
FROM emscripten/emsdk:7.0.3@sha256:703408bd4840c3e2be1a774b7887bd2f70371e4be59c797a3de04e5e09144a11 AS toolchain
# This image already has make, g++, cmake and git, so nothing is installed from package mirrors.
WORKDIR /app

# FineWeb-Edu samples for the suites and the page's document picker: rows.json (20 documents) and large.json (8 long ones,
# 30-110 KB each). Never downloaded here: `make fineweb-cache` downloads them once into .cache/fineweb, and builds pass that
# directory in place of this stage (`make site` and `make suites` do; by hand, `docker build --build-context
# fineweb=.cache/fineweb ...`; CI restores it from the Actions cache). Without them this stage is two empty answers: the suites
# run on their built-in documents and skip the long-document checks, and the page says it has no sample. A directory holding
# only rows.json (an older cache) works too: the fwdata stage copies the whole stage and converts whichever answers it holds.
FROM scratch AS fineweb
COPY <<EOF /rows.json
{}
EOF
COPY <<EOF /large.json
{}
EOF

# The FineWeb-Edu samples as files (tests/data/fineweb-edu and -large), for the suites and the page's document picker. The
# converter (tests/fineweb.cpp) only reads JSON and writes files, so it is built without optimization: the fastest compile.
FROM toolchain AS fwdata
COPY --from=fineweb / /tmp/fineweb/
COPY Makefile ./
COPY src/ src/
COPY tests/fineweb.cpp tests/
RUN make build/fineweb CXXFLAGS="-std=c++17 -O0 -pthread" && \
    (build/fineweb tests/data/fineweb-edu < /tmp/fineweb/rows.json || mkdir -p tests/data/fineweb-edu) && \
    (build/fineweb tests/data/fineweb-edu-large < /tmp/fineweb/large.json || mkdir -p tests/data/fineweb-edu-large)

# Wasm layer: only invalidated when the C++ core, store or build script change.
FROM toolchain AS wasm
COPY build.sh ./
COPY src/ src/
RUN sh build.sh

# The stages below are independent, so BuildKit builds them side by side, and CI (.github/workflows/pages.yml) runs each
# target in a job of its own: no stage waits for another's tests. All C++, no Node.
# A compile step copies only what it compiles: index.html, README.md and the samples come in after it, where a suite reads or
# embeds them, and the suites' copy of tests/ leaves out driver.cpp. So editing the page, the README or the page driver reruns
# the suites but recompiles none of them (the driver itself is compiled in driver-build).

# Native engine suite (analyzer, reasoner, golden set, corpus, ...) and the workload, compiled side by side, then run on the
# samples. Their digests are what the wasm builds must print in the browser.
FROM toolchain AS native-build
COPY Makefile ./
COPY src/ src/
COPY --exclude=driver.cpp tests/ tests/
RUN make -j2 build/run build/bench
FROM native-build AS native-run
# The golden suite reads index.html (the page's demo sources and questions).
COPY index.html ./
COPY --from=fwdata /app/tests/data/ tests/data/
RUN mkdir -p out && build/run > out/native-run.txt; s=$?; cat out/native-run.txt; [ $s -eq 0 ] && \
    build/bench 200 > out/native-bench.txt && cat out/native-bench.txt
FROM scratch AS native-tests
COPY --from=native-run /app/out/ /

# The store suite (the store holds only .synprog meaning programs), meaning-cli and the analyzer's own main, compiled side by side.
FROM toolchain AS store-build
COPY Makefile ./
COPY src/ src/
COPY --exclude=driver.cpp tests/ tests/
RUN make -j3 build/store build/meaning-cli build/meaning
FROM store-build AS store-run
# The store suite checks that README.md states the release and formats.
COPY README.md ./
COPY --from=fwdata /app/tests/data/ tests/data/
RUN build/store && mkdir -p out && echo "store suite passed" > out/store.txt
FROM scratch AS store-tests
COPY --from=store-run /app/out/ /

# The C++ suites and the workload as wasm programs (build.sh tests), threaded and single-threaded, with the samples embedded.
# SUITES picks some of run, run-st, bench and bench-st (all by default): CI builds each in its own job. They are compiled to
# objects first, then linked with index.html and the samples embedded, so a page edit or a new sample only relinks.
FROM toolchain AS suite-objects
ARG SUITES="run run-st bench bench-st"
COPY build.sh ./
COPY src/ src/
COPY --exclude=driver.cpp tests/ tests/
RUN STEP=compile sh build.sh tests $SUITES
FROM suite-objects AS suite-build
COPY index.html ./
COPY --from=fwdata /app/tests/data/ tests/data/
RUN STEP=link sh build.sh tests $SUITES

# tests/driver: Chromium from C++, for the suites in the browser and the page test. This image is the CI runner's Ubuntu
# release, so the binary runs there.
FROM toolchain AS driver-build
COPY Makefile ./
COPY src/ src/
COPY tests/driver.cpp tests/
RUN make build/driver

# Native tools for the very large sample, outside the suites and the site: fineweb (the streaming checker and converter: make
# fineweb-xl-cache), xl (the scale test: make xl-test), meaning-cli (ingest, sketch build) and quality (what a 1/1000 program
# still answers, against every fact the text states: tests/quality.cpp), built in the same pinned image:
#   docker build --target tools -o build/tools .
# then build/tools/xl .cache/fineweb-xl (the sample itself is never part of a build's context: 1 GiB).
FROM toolchain AS tools-build
COPY Makefile ./
COPY src/ src/
COPY --exclude=driver.cpp tests/ tests/
RUN make -j2 build/fineweb build/xl build/meaning-cli build/quality
FROM scratch AS tools
COPY --from=tools-build /app/build/fineweb /app/build/xl /app/build/meaning-cli /app/build/quality /

# The prose reader alone (src/prose.cpp, standard library only; compiles in seconds): what it reads from FineWeb pages, with a
# sample of facts and their sentences to judge by hand.
#   docker build --target prose-tool -o build/prose-tool .   then build/prose-tool/prose PAGE.json...
FROM toolchain AS prose-tool-build
COPY src/prose.cpp src/
COPY tests/prose_tool.cpp tests/
RUN mkdir -p build && g++ -std=c++17 -O2 -Wall tests/prose_tool.cpp -o build/prose
FROM scratch AS prose-tool
COPY --from=prose-tool-build /app/build/prose /

# Site layer: static files for GitHub Pages / any web server. It does not run the suites itself: CI deploys it only once every
# suite job has passed (and make check builds every suite target locally).
# Built on the toolchain image (already pulled and pinned) rather than another base image.
FROM toolchain AS pages
COPY index.html codemap.html meaning.js coi.js qpu.js /pages/
ARG BUILD_ID=dev
RUN sed -i "s#'./meaning.js'#'./meaning.js?v=${BUILD_ID}'#; s#BUILD_ID = 'dev'#BUILD_ID = '${BUILD_ID}'#" /pages/index.html

FROM scratch AS site
COPY --from=wasm /app/meaning-core.mjs /app/meaning-core.wasm /app/meaning-core-st.mjs /app/meaning-core-st.wasm /
COPY --from=fwdata /app/tests/data/fineweb-edu/ /fineweb/
COPY --from=fwdata /app/tests/data/fineweb-edu-large/ /fineweb/large/
COPY --from=pages /pages/ /

# The site and the driver that tests it (CI's site job: the page test on a PR's own build, and the driver for the deployed one).
FROM scratch AS site-kit
COPY --from=site / /site/
COPY --from=driver-build /app/build/driver /driver

# Some of the wasm suites and the driver that runs them in Chromium (CI's browser jobs; SUITES as above).
FROM scratch AS browser-kit
COPY --from=suite-build /app/build/wasm/ /suites/
COPY --from=driver-build /app/build/driver /driver

# Every wasm suite and the native digests they must reproduce, for tests/driver (make suites, make browser-test).
FROM scratch AS browser-tests
COPY --from=suite-build /app/build/wasm/ /
COPY --from=native-run /app/out/ /
