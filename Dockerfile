# syntax=mirror.gcr.io/docker/dockerfile:1@sha256:572cebbc2b15e6f84c077742952674889cb63cd5e9b80abdffcbe587b6f19183
# The meaning engine is a Conforma program (src/engine/*.conforma), compiled ahead of time by the Conforma compiler of the
# conforma/ submodule (svr-net/conforma, pinned by its commit). The prose reader it calls is C++ (src/prose.cpp, through
# src/bridge.cpp). Layers are ordered from least to most often changed; each stage copies only the files it reads.
# Inputs are pinned: the frontend (above) and the base image by digest, through mirror.gcr.io; nothing is installed from
# package mirrors.
#
#   docker build --target test -o out .     the engine's tests: tests/engine (Conforma) and tests/cli.sh (the executable)
#   docker build --target tools -o out .    the `meaning` executable alone (Ubuntu 24.04, glibc 2.39)
#   docker build --target wasm-test -o out . the WebAssembly library under Node.js (tests/wasm_test.mjs)
#   docker build --target site -o _site .   the page, the WebAssembly library and the samples
#   docker build --target quality -o out .  the quality gate: tests/quality scored, the report in out/quality.md
FROM mirror.gcr.io/emscripten/emsdk:7.0.5@sha256:b65cf3fb6a6737d45401458342164e1e5a1f20b5917bc4dc6c445bae6a0f10c1 AS toolchain
# make, g++ 13, cmake, em++ and Node.js are in this image.
WORKDIR /app

# FineWeb-Edu samples, as the datasets server answers: rows.json (20 documents) and large.json (8 long ones). Never downloaded
# here: `make fineweb-cache` downloads them once into .cache/fineweb, and builds pass that directory in place of this stage
# (`docker build --build-context fineweb=.cache/fineweb ...`; CI restores it from the Actions cache). Without them this stage
# is two empty answers, and the checks that read them say so and pass over them.
FROM scratch AS fineweb
COPY <<EOF /rows.json
{}
EOF
COPY <<EOF /large.json
{}
EOF

# ---------------------------------------------------------------- Conforma, from the submodule
# The compiler and its native runtime (/opt/conforma: bin/conforma, lib/libconforma.a, include/conforma).
FROM toolchain AS conforma
COPY conforma/CMakeLists.txt conforma/
COPY conforma/include/ conforma/include/
COPY conforma/src/ conforma/src/
RUN cmake -S conforma -B /conforma-build -DCMAKE_BUILD_TYPE=Release -DCONFORMA_TESTS=OFF > /dev/null \
 && { cmake --build /conforma-build -j"$(nproc)" > /conforma-build.txt 2>&1 || { tail -50 /conforma-build.txt; exit 1; }; } \
 && cmake --install /conforma-build --prefix /opt/conforma > /dev/null

# Its runtime compiled for WebAssembly, as Conforma's own Dockerfile compiles it: what `conforma build --target wasm` links.
FROM toolchain AS conforma-wasm
COPY conforma/include/ conforma/include/
COPY conforma/src/ conforma/src/
RUN mkdir -p /wasm \
 && ls conforma/src/*.cpp | grep -v '/main.cpp$' | xargs -P "$(nproc)" -I{} sh -c \
      'em++ -std=c++20 -O2 -ffp-contract=off -fwasm-exceptions -Iconforma/include -Iconforma/src -c {} -o /wasm/$(basename {} .cpp).o' \
 && emar rcs /wasm/libconforma.a /wasm/*.o

# ---------------------------------------------------------------- the engine
FROM conforma AS engine-build
COPY src/prose.cpp src/bridge.hpp src/bridge.cpp src/
COPY src/engine/ src/engine/
RUN mkdir -p build && /opt/conforma/bin/conforma build src/engine/main.conforma -o build/meaning

FROM scratch AS tools
COPY --from=engine-build /app/build/meaning /meaning

# The engine's tests: the modules checked one by one (tests/engine/engine_test.conforma against its .expected), then the
# executable as a user runs it (tests/cli.sh), on the built-in texts and the FineWeb-Edu samples.
FROM engine-build AS test-build
COPY tests/engine/ tests/engine/
RUN /opt/conforma/bin/conforma build tests/engine/engine_test.conforma -o build/engine_test
FROM test-build AS test-run
COPY tests/cli.sh tests/
COPY tests/texts/ tests/texts/
COPY --from=fineweb / tests/fineweb/
RUN mkdir -p /out \
 && { build/engine_test > /out/engine_test.txt 2>&1; s=$?; cat /out/engine_test.txt; [ $s -eq 0 ]; } \
 && diff -u tests/engine/engine_test.expected /out/engine_test.txt \
 && { sh tests/cli.sh build/meaning > /out/cli.txt 2>&1; s=$?; cat /out/cli.txt; [ $s -eq 0 ]; }
FROM scratch AS test
COPY --from=test-run /out/ /

# The quality gate (tests/quality, see its README.md): the executable measured on two gold sets of FineWeb-Edu sentences
# (precision and recall of the facts read) and on constructed checks (what is read, what follows, what is found), as a
# report in Markdown (/quality.md). It fails when a number falls below tests/quality/baseline.txt or a check fails, and every
# deploy and release waits for it (.github/workflows/pages.yml).
FROM engine-build AS quality-run
COPY tests/quality/ tests/quality/
RUN mkdir -p /out && { node tests/quality/score.mjs build/meaning tests/quality > /out/quality.md; s=$?; cat /out/quality.md; [ $s -eq 0 ]; }
FROM scratch AS quality
COPY --from=quality-run /out/ /

# The prose reader alone (src/prose.cpp, standard library only): what it reads from FineWeb pages, with a sample of facts and
# their sentences to judge by hand. docker build --target prose-tool -o build/prose-tool .; then build/prose-tool/prose PAGE.json...
FROM toolchain AS prose-tool-build
COPY src/prose.cpp src/
COPY tests/prose_tool.cpp tests/
RUN mkdir -p build && g++ -std=c++17 -O2 -Wall tests/prose_tool.cpp -o build/prose
FROM scratch AS prose-tool
COPY --from=prose-tool-build /app/build/prose /

# ---------------------------------------------------------------- the page
# The engine as a WebAssembly library (`export def` in src/engine/lib.conforma): meaning-core.js and meaning-core.wasm.
FROM conforma AS wasm-build
COPY --from=conforma-wasm /wasm/libconforma.a /opt/conforma/lib/wasm/libconforma.a
COPY src/prose.cpp src/bridge.hpp src/bridge.cpp src/
COPY src/engine/ src/engine/
RUN mkdir -p build/wasm && /opt/conforma/bin/conforma build --target wasm --lib src/engine/lib.conforma -o build/wasm/meaning-core

# The library under Node.js through meaning.js, as the page calls it.
FROM wasm-build AS wasm-run
COPY meaning.js ./
COPY tests/wasm_test.mjs tests/
COPY tests/texts/ tests/texts/
RUN mkdir -p /out && { node tests/wasm_test.mjs build/wasm > /out/wasm.txt 2>&1; s=$?; cat /out/wasm.txt; [ $s -eq 0 ]; }
FROM scratch AS wasm-test
COPY --from=wasm-run /out/ /

FROM toolchain AS pages
COPY index.html codemap.html meaning.js /pages/
ARG BUILD_ID=dev
RUN sed -i "s#'./meaning.js'#'./meaning.js?v=${BUILD_ID}'#; s#BUILD_ID = 'dev'#BUILD_ID = '${BUILD_ID}'#" /pages/index.html

FROM scratch AS site
COPY --from=wasm-build /app/build/wasm/ /
COPY --from=fineweb / /fineweb/
COPY --from=pages /pages/ /
