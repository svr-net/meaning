# syntax=docker/dockerfile:1@sha256:572cebbc2b15e6f84c077742952674889cb63cd5e9b80abdffcbe587b6f19183
# Layers are ordered from least to most frequently changed so rebuilds reuse the cache.
# Inputs are pinned: the Dockerfile frontend (above) and the base image by digest, libgit2 by commit, and nothing is installed
# from package mirrors, so a rebuild cannot pick up different upstream content. To upgrade one, change its tag and pin together.
# (The optional FineWeb-Edu sample is not fetched here: it is downloaded once, outside the build, and passed in; see the fineweb stage.)
FROM emscripten/emsdk:7.0.1@sha256:73aece2e0ab748487945ad117b79fc4d277e9f656e54fc800a9b1a0a6562715b AS toolchain
# This image already has make, g++, cmake and git, so nothing is installed from package mirrors.
WORKDIR /app

# libgit2 compiled to WebAssembly (static lib + headers in /opt/libgit2-wasm). Only invalidated by a version bump.
# Built with atomics (-pthread) and SIMD so it links into the threaded core (shared memory); it is still only called from one
# thread (THREADSAFE=OFF: the store serializes its calls).
# libgit2's overflow macros use __builtin_u{add,mul}_overflow (unsigned int *) where SIZE_MAX == UINT_MAX; on wasm32 size_t is
# unsigned long of the same width, which Emscripten 4+'s clang reports as an incompatible-pointer-types error. The types have the
# same size and representation, so it stays a warning here.
# v1.9.0, fetched by its commit: git verifies the content against the commit id, so it cannot change under the tag.
FROM toolchain AS libgit2
ARG LIBGIT2_COMMIT=338e6fb681369ff0537719095e22ce9dc602dbf0
ADD https://github.com/libgit2/libgit2.git#${LIBGIT2_COMMIT} /tmp/libgit2
RUN cd /tmp/libgit2 && mkdir build && cd build \
    && emcmake cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_CLI=OFF -DBUILD_EXAMPLES=OFF \
       -DUSE_HTTPS=OFF -DUSE_SSH=OFF -DUSE_NTLMCLIENT=OFF -DUSE_GSSAPI=OFF -DUSE_NSEC=OFF -DTHREADSAFE=OFF -DUSE_ICONV=OFF \
       -DREGEX_BACKEND=builtin -DUSE_BUNDLED_ZLIB=ON -DUSE_HTTP_PARSER=builtin -DUSE_SHA1=CollisionDetection -DUSE_SHA256=Builtin \
       -DCMAKE_C_FLAGS="-pthread -msimd128 -Wno-error=incompatible-pointer-types" -DCMAKE_INSTALL_PREFIX=/opt/libgit2-wasm \
    && emmake make -j"$(nproc)" install \
    && rm -rf /tmp/libgit2

# libgit2 built natively, for the git store suite (tests/store_test.cpp): the same commit and options, without emscripten.
FROM toolchain AS libgit2-native
ARG LIBGIT2_COMMIT=338e6fb681369ff0537719095e22ce9dc602dbf0
ADD https://github.com/libgit2/libgit2.git#${LIBGIT2_COMMIT} /tmp/libgit2
RUN cd /tmp/libgit2 && mkdir build && cd build \
    && cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_CLI=OFF -DBUILD_EXAMPLES=OFF \
       -DUSE_HTTPS=OFF -DUSE_SSH=OFF -DUSE_NTLMCLIENT=OFF -DUSE_GSSAPI=OFF -DUSE_NSEC=OFF -DTHREADSAFE=OFF -DUSE_ICONV=OFF \
       -DREGEX_BACKEND=builtin -DUSE_BUNDLED_ZLIB=ON -DUSE_HTTP_PARSER=builtin -DUSE_SHA1=CollisionDetection -DUSE_SHA256=Builtin \
       -DCMAKE_INSTALL_PREFIX=/opt/libgit2 \
    && make -j"$(nproc)" install \
    && rm -rf /tmp/libgit2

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
FROM libgit2 AS wasm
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

# The git store suite (libgit2 built natively), meaning-cli and the analyzer's own main, compiled side by side.
FROM toolchain AS store-build
COPY --from=libgit2-native /opt/libgit2 /opt/libgit2
COPY Makefile ./
COPY src/ src/
COPY --exclude=driver.cpp tests/ tests/
RUN make -j3 build/store build/meaning-cli build/meaning LIBGIT2=/opt/libgit2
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
# fineweb-xl-cache), xl (the scale test: make xl-test) and meaning-cli (ingest, verify-capsules), built in the same pinned image:
#   docker build --target tools -o build/tools .
# then build/tools/xl .cache/fineweb-xl (the sample itself is never part of a build's context: 1 GiB).
FROM toolchain AS tools-build
COPY --from=libgit2-native /opt/libgit2 /opt/libgit2
COPY Makefile ./
COPY src/ src/
COPY --exclude=driver.cpp tests/ tests/
RUN make build/fineweb build/xl build/meaning-cli LIBGIT2=/opt/libgit2
FROM scratch AS tools
COPY --from=tools-build /app/build/fineweb /app/build/xl /app/build/meaning-cli /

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
