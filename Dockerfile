# syntax=docker/dockerfile:1@sha256:572cebbc2b15e6f84c077742952674889cb63cd5e9b80abdffcbe587b6f19183
# Layers are ordered from least to most frequently changed so rebuilds reuse the cache.
# Inputs are pinned: the Dockerfile frontend (above) and the base image by digest, libgit2 by commit, and nothing is installed
# from package mirrors, so a rebuild cannot pick up different upstream content. To upgrade one, change its tag and pin together.
# (The optional FineWeb-Edu sample below is fetched live; it is data for the page's picker, not part of the build.)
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

# FineWeb-Edu sample (20 documents) for the suites and the page's document picker, fetched live with curl: the optional HF_TOKEN
# build secret is sent only to huggingface.co. Failure is non-fatal (the suites then run on their built-in documents).
FROM toolchain AS fineweb
RUN --mount=type=secret,id=HF_TOKEN \
    T="$(cat /run/secrets/HF_TOKEN 2>/dev/null || true)"; \
    curl -sSf --max-time 120 ${T:+-H "Authorization: Bearer $T"} -o /rows.json \
      'https://datasets-server.huggingface.co/rows?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&offset=0&length=20' \
    || echo '{}' > /rows.json

# Wasm layer: only invalidated when the C++ core, store or build script change.
FROM libgit2 AS wasm
COPY build.sh ./
COPY src/ src/
RUN sh build.sh

# Test layer, all C++ (no Node): the engine suites (analyzer, reasoner, golden set, corpus) and the git store suite natively,
# then the same suites built to wasm for the browser (tests/driver runs those in Chromium: make browser-test, and the e2e job).
FROM wasm AS test
COPY --from=libgit2-native /opt/libgit2 /opt/libgit2
COPY --from=fineweb /rows.json /tmp/rows.json
COPY Makefile index.html README.md ./
COPY tests/ tests/
RUN make build/fineweb && (build/fineweb tests/data/fineweb-edu < /tmp/rows.json || mkdir -p tests/data/fineweb-edu)
RUN make test store-test cli LIBGIT2=/opt/libgit2
RUN sh build.sh tests && make build/bench && build/run > build/wasm/native-run.txt && build/bench 200 > build/wasm/native-bench.txt

# Site layer: static files for GitHub Pages / any web server. Depends on test so failures stop the build.
# Built on the toolchain image (already pulled and pinned) rather than another base image.
FROM toolchain AS pages
COPY index.html meaning.js coi.js qpu.js /pages/
ARG BUILD_ID=dev
RUN sed -i "s#'./meaning.js'#'./meaning.js?v=${BUILD_ID}'#; s#BUILD_ID = 'dev'#BUILD_ID = '${BUILD_ID}'#" /pages/index.html

FROM scratch AS site
COPY --from=test /app/meaning-core.mjs /app/meaning-core.wasm /app/meaning-core-st.mjs /app/meaning-core-st.wasm /
COPY --from=test /app/tests/data/fineweb-edu/ /fineweb/
COPY --from=pages /pages/ /

# The wasm suites and the native digests they must reproduce, for tests/driver in the e2e job (not deployed).
FROM scratch AS browser-tests
COPY --from=test /app/build/wasm/ /
