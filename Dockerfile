# syntax=docker/dockerfile:1@sha256:572cebbc2b15e6f84c077742952674889cb63cd5e9b80abdffcbe587b6f19183
# Layers are ordered from least to most frequently changed so rebuilds reuse the cache.
# Inputs are pinned: the Dockerfile frontend (above) and the base image by digest, libgit2 by commit, and nothing is installed
# from package mirrors, so a rebuild cannot pick up different upstream content. To upgrade one, change its tag and pin together.
# (The optional FineWeb-Edu sample below is fetched live; it is data for the page's picker, not part of the build.)
FROM emscripten/emsdk:3.1.64@sha256:8847dad4171ebc8a53d9ae5cda86a2546ef5b2e68834c14dc1ba2b2962e125cc AS toolchain
# This image already has make, g++, cmake and git, so nothing is installed from package mirrors.
WORKDIR /app

# libgit2 compiled to WebAssembly (static lib + headers in /opt/libgit2-wasm). Only invalidated by a version bump.
# Built with atomics (-pthread) and SIMD so it links into the threaded core (shared memory); it is still only called from one
# thread (THREADSAFE=OFF: the store serializes its calls).
# v1.9.0, fetched by its commit: git verifies the content against the commit id, so it cannot change under the tag.
FROM toolchain AS libgit2
ARG LIBGIT2_COMMIT=338e6fb681369ff0537719095e22ce9dc602dbf0
ADD https://github.com/libgit2/libgit2.git#${LIBGIT2_COMMIT} /tmp/libgit2
RUN cd /tmp/libgit2 && mkdir build && cd build \
    && emcmake cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_CLI=OFF -DBUILD_EXAMPLES=OFF \
       -DUSE_HTTPS=OFF -DUSE_SSH=OFF -DUSE_NTLMCLIENT=OFF -DUSE_GSSAPI=OFF -DUSE_NSEC=OFF -DTHREADSAFE=OFF -DUSE_ICONV=OFF \
       -DREGEX_BACKEND=builtin -DUSE_BUNDLED_ZLIB=ON -DUSE_HTTP_PARSER=builtin -DUSE_SHA1=CollisionDetection -DUSE_SHA256=Builtin \
       -DCMAKE_C_FLAGS="-pthread -msimd128" -DCMAKE_INSTALL_PREFIX=/opt/libgit2-wasm \
    && emmake make -j"$(nproc)" install \
    && rm -rf /tmp/libgit2

# Wasm layer: only invalidated when the C++ core, store or build script change.
FROM libgit2 AS wasm
COPY build.sh ./
COPY src/ src/
RUN sh build.sh

# Test layer: native + wasm (analyzer, reasoner, golden set and git store) tests; invalidated when tests, the JS wrapper or the golden set change.
FROM wasm AS test
COPY Makefile ./
COPY package.json meaning.js golden.js ./
COPY tests/ tests/
# /emsdk/node is a directory shadowing `node` on PATH, so pass the binary explicitly.
RUN make test NODE="$(ls /emsdk/node/*/bin/node)"

# FineWeb-Edu sample for the page's document picker. Uses the optional HF_TOKEN build secret; failure is non-fatal.
FROM test AS fineweb
RUN --mount=type=secret,id=HF_TOKEN \
    HF_TOKEN="$(cat /run/secrets/HF_TOKEN 2>/dev/null || true)" "$(ls /emsdk/node/*/bin/node)" tests/fetch-fineweb.mjs 20 \
    || mkdir -p tests/data/fineweb-edu

# Site layer: static files for GitHub Pages / any web server. Depends on test so failures stop the build.
# Built on the toolchain image (already pulled and pinned) rather than another base image.
FROM toolchain AS pages
COPY index.html meaning.js golden.js /pages/
ARG BUILD_ID=dev
RUN sed -i "s#'./meaning.js'#'./meaning.js?v=${BUILD_ID}'#; s#'./golden.js'#'./golden.js?v=${BUILD_ID}'#; s#BUILD_ID = 'dev'#BUILD_ID = '${BUILD_ID}'#" /pages/index.html

FROM scratch AS site
COPY --from=test /app/meaning-core.mjs /app/meaning-core.wasm /
COPY --from=fineweb /app/tests/data/fineweb-edu/ /fineweb/
COPY --from=pages /pages/ /
