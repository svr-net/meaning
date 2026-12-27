# syntax=mirror.gcr.io/docker/dockerfile:1@sha256:572cebbc2b15e6f84c077742952674889cb63cd5e9b80abdffcbe587b6f19183
# The meaning engine is a Conforma program (src/engine/*.conforma), compiled ahead of time by the Conforma compiler of the
# conforma/ submodule (svr-net/conforma, pinned by its release). It reads text by Conforma's link grammar (std:links) with the
# Link Grammar project's English dictionary (the `grammar` stage, grammar/README.md). Layers are ordered from
# least to most often changed; each stage copies only the files it reads. Inputs are pinned: the frontend (above) and the
# base image by digest, through mirror.gcr.io, and the dictionary by its SHA-256; nothing is installed from package mirrors.
#
#   docker build --target test -o out .     the engine's tests: tests/engine (Conforma) and tests/cli.sh (the executable)
#   docker build --target tools -o out .    the `meaning` executable and its grammar, en.grammar (Ubuntu 24.04, glibc 2.39)
#   docker build --target wasm-test -o out . the WebAssembly library under Node.js (tests/wasm_test.mjs)
#   docker build --target site -o _site .   the page, the WebAssembly library and the samples
#   docker build --target quality -o out .  the quality gate: tests/quality scored, the report in out/quality.md
FROM mirror.gcr.io/emscripten/emsdk:7.0.5@sha256:b65cf3fb6a6737d45401458342164e1e5a1f20b5917bc4dc6c445bae6a0f10c1 AS toolchain
# make, g++ 13, cmake, em++ and Node.js are in this image.
WORKDIR /app

# FineWeb-Edu samples, as the datasets server answers: rows.json (20 documents), large.json (8 long ones) and
# larger.json (6 of 449 to 641 KB). Never downloaded here: `make fineweb-cache` downloads them once into .cache/fineweb, and
# builds pass that directory in place of this stage (`docker build --build-context fineweb=.cache/fineweb ...`; CI restores it
# from the Actions cache). Without them this stage is three empty answers, and the checks that read them say so and pass over
# them.
FROM scratch AS fineweb
COPY <<EOF /rows.json
{}
EOF
COPY <<EOF /large.json
{}
EOF
COPY <<EOF /larger.json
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

# ---------------------------------------------------------------- the grammar
# What the reader reads English by: the English dictionary of the Link Grammar project, release 5.12.5 (LGPL 2.1;
# grammar/README.md), pinned by the SHA-256 of its source archive, amended and compiled by Conforma (grammar/compile.conforma,
# std:links). The same dictionary gives the same bytes on every machine.
FROM conforma AS grammar
ADD --checksum=sha256:04d04c6017a99f38e1cef1fee8238d2c444fffc90989951cfd64331f156d0340 \
    https://codeload.github.com/opencog/link-grammar/tar.gz/refs/tags/link-grammar-5.12.5 /link-grammar.tar.gz
RUN mkdir -p /dictionary && tar -xzf /link-grammar.tar.gz -C /dictionary --strip-components=2 \
      link-grammar-link-grammar-5.12.5/data/en
# WordNet 3.1's database files, as the npm package wordnet-db carries them unchanged (grammar/README.md).
ADD --checksum=sha256:9b93831ae01771d02f360c1ebf3fe415ed2426a31f2201cb0943025c7403e79a \
    https://registry.npmjs.org/wordnet-db/-/wordnet-db-3.1.14.tgz /wordnet.tgz
RUN mkdir -p /wordnet && tar -xzf /wordnet.tgz -C /wordnet --strip-components=2 package/dict/data.noun package/dict/index.noun \
      package/dict/data.verb package/dict/index.verb
COPY grammar/compile.conforma grammar/types.conforma grammar/phrases.txt grammar/
COPY src/engine/english.conforma src/engine/grammar.conforma src/engine/spheres.conforma src/engine/
RUN /opt/conforma/bin/conforma build grammar/compile.conforma -o /compile && \
    /compile --threads 4 /dictionary en /wordnet grammar/phrases.txt /en.grammar
# Its SHA-256, beside it on the site: the page keeps the grammar in IndexedDB under it and downloads it only when it changes.
RUN sha256sum /en.grammar | cut -c1-64 > /en.grammar.sha256

# ---------------------------------------------------------------- the engine
# The executable reads its grammar from MEANING_GRAMMAR, else from en.grammar beside where it was built (/app/build).
FROM conforma AS engine-build
COPY src/bridge.hpp src/bridge.cpp src/
COPY src/engine/ src/engine/
RUN mkdir -p build && /opt/conforma/bin/conforma build src/engine/main.conforma -o build/meaning
COPY --from=grammar /en.grammar build/en.grammar

FROM scratch AS tools
COPY --from=engine-build /app/build/meaning /meaning
COPY --from=engine-build /app/build/en.grammar /en.grammar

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

# The quality gate (tests/quality, see its README.md): the executable measured on three gold sets of FineWeb-Edu sentences, one
# of them read in whole documents (precision and recall of the facts read), and on constructed checks (what is read, what
# follows, what is found), and by the backtest, which writes sentences from facts with the nouns and verbs of WordNet and reads them
# back; as a report in Markdown (/quality.md). It fails when a number falls below tests/quality/baseline.txt or a check fails,
# and every deploy and release waits for it (.github/workflows/pages.yml).
FROM engine-build AS quality-run
COPY tests/quality/ tests/quality/
COPY --from=fineweb / tests/fineweb/
COPY --from=grammar /wordnet/ /wordnet/
RUN mkdir -p /out && { node tests/quality/score.mjs build/meaning tests/quality tests/fineweb/larger.json /wordnet > /out/quality.md; s=$?; cat /out/quality.md; [ $s -eq 0 ]; }
FROM scratch AS quality
COPY --from=quality-run /out/ /

# ---------------------------------------------------------------- the page
# The engine as a WebAssembly library (`export def` in src/engine/lib.conforma): meaning-core.js and meaning-core.wasm.
FROM conforma AS wasm-build
COPY --from=conforma-wasm /wasm/libconforma.a /opt/conforma/lib/wasm/libconforma.a
COPY src/bridge.hpp src/bridge.cpp src/
COPY src/engine/ src/engine/
RUN mkdir -p build/wasm && /opt/conforma/bin/conforma build --target wasm --lib src/engine/lib.conforma -o build/wasm/meaning-core

# The library under Node.js through meaning.js, as the page calls it.
FROM wasm-build AS wasm-run
COPY --from=grammar /en.grammar build/wasm/en.grammar
COPY meaning.js ./
COPY tests/wasm_test.mjs tests/
COPY tests/texts/ tests/texts/
RUN mkdir -p /out && { node tests/wasm_test.mjs build/wasm > /out/wasm.txt 2>&1; s=$?; cat /out/wasm.txt; [ $s -eq 0 ]; }
FROM scratch AS wasm-test
COPY --from=wasm-run /out/ /

FROM toolchain AS pages
COPY Dockerfile index.html tandem.html meaning.js /count/
COPY src/ /count/src/
COPY grammar/ /count/grammar/
COPY tests/ /count/tests/
COPY index.html codemap.html tandem.html meaning.js /pages/
# The code map's line counts are counted here, so that none can be out of date.
RUN cd /count && grep -o 'data-lines="[^"]*"' /pages/codemap.html | sed 's/^data-lines="//; s/"$//' | while read -r files; do \
      n=$(cat $files | wc -l) && [ "$n" -gt 0 ] && sed -i "s#data-lines=\"$files\">-<#>$n<#" /pages/codemap.html || exit 1; \
    done && ! grep -q 'data-lines' /pages/codemap.html
ARG BUILD_ID=dev
RUN sed -i "s#'./meaning.js'#'./meaning.js?v=${BUILD_ID}'#; s#BUILD_ID = 'dev'#BUILD_ID = '${BUILD_ID}'#" /pages/index.html

FROM scratch AS site
COPY --from=wasm-build /app/build/wasm/ /
COPY --from=grammar /en.grammar /en.grammar.sha256 /
COPY --from=fineweb /rows.json /large.jso[n] /fineweb/
COPY --from=pages /pages/ /
