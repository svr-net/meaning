# syntax=docker/dockerfile:1
# Layers are ordered from least to most frequently changed so rebuilds reuse the cache.
FROM emscripten/emsdk:3.1.64 AS toolchain
RUN apt-get update && apt-get install -y --no-install-recommends make g++ pkg-config libgit2-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /app

# Wasm layer: only invalidated when the C++ core or build script change.
FROM toolchain AS wasm
COPY build.sh ./
COPY src/ src/
RUN sh build.sh

# Test layer: native + wasm tests; invalidated when tests or JS wrapper change.
FROM wasm AS test
COPY Makefile ./
COPY package.json meaning.js ./
COPY server.mjs ./
COPY tests/ tests/
# /emsdk/node is a directory shadowing `node` on PATH, so pass the binary explicitly.
RUN make test NODE="$(ls /emsdk/node/*/bin/node)"

# Store CLI (libgit2) is built and tested in the test layer; export it with `--target store-cli`.
FROM scratch AS store-cli
COPY --from=test /app/build/meaning-store /meaning-store

# Site layer: static files for GitHub Pages / any web server. Depends on test so failures stop the build.
FROM scratch AS site
COPY --from=test /app/meaning.wasm /meaning.wasm
COPY index.html meaning.js /
