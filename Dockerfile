# syntax=mirror.gcr.io/docker/dockerfile:1@sha256:572cebbc2b15e6f84c077742952674889cb63cd5e9b80abdffcbe587b6f19183
# The meaning engine is a Conforma program (src/engine/*.conforma), compiled ahead of time by the Conforma compiler of the
# conforma/ submodule (svr-net/conforma, pinned by its release). It reads text by Conforma's link grammar (std:links) and its grammar
# of English (the `language` stage, grammar/README.md). Layers are ordered from
# least to most often changed; each stage copies only the files it reads. Inputs are pinned: the frontend (above) and the
# base image by digest, through mirror.gcr.io, and WordNet, which only the quality gate reads, by its SHA-256; nothing is installed from
# package mirrors.
#
#   docker build --target test -o out .     the engine's tests: tests/engine, tests/cli.sh (the executable) and tests/index_test.mjs
#   docker build --target tools -o out .    the `meaning` executable, its grammar, en.grammar, and en.words (Ubuntu 24.04, glibc 2.39)
#   docker build --target wasm-test -o out . the WebAssembly library under Node.js (tests/wasm_test.mjs)
#   docker build --target site -o _site .   the page, the WebAssembly library and the samples
#   docker build --target quality -o out .  the quality gate: tests/quality scored, the report in out/quality.md
#   docker build --target coverage -o out . which lines of the engine its tests run, 95 of 100 at least: out/coverage.md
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

# Its runtime compiled for WebAssembly, as Conforma's own Dockerfile compiles it but with vector instructions (-msimd128), which make the
# links between near names in half the time: what `conforma build --target wasm` links.
FROM toolchain AS conforma-wasm
COPY conforma/include/ conforma/include/
COPY conforma/src/ conforma/src/
RUN mkdir -p /wasm \
 && ls conforma/src/*.cpp | grep -v '/main.cpp$' | xargs -P "$(nproc)" -I{} sh -c \
      'em++ -std=c++20 -O2 -msimd128 -ffp-contract=off -fwasm-exceptions -Iconforma/include -Iconforma/src -c {} -o /wasm/$(basename {} .cpp).o' \
 && emar rcs /wasm/libconforma.a /wasm/*.o

# ---------------------------------------------------------------- the language
# What the reader reads English by, two files of the space's own bytes, loaded as they are (grammar/README.md): Conforma's grammar, the
# same whatever is read, and the words that fill its patterns, which a store keeps. The page takes them packed, and by the words' SHA-256
# whether it has them.
FROM toolchain AS language
COPY conforma/grammar/en.grammar grammar/en.words /
RUN mkdir /packed && for f in en.grammar en.words; do gzip -9 -n -c /$f > /packed/$f.gz; done \
 && sha256sum /en.words | cut -c1-64 > /packed/en.words.sha256

# ---------------------------------------------------------------- the engine
# The executable reads its grammar from MEANING_GRAMMAR, else from en.grammar beside where it was built (/app/build), and en.words beside it.
FROM conforma AS engine-build
COPY src/engine/ src/engine/
# A warning fails the build too: the space's links between near neighbours made and used by no question (W0601) is one.
RUN mkdir -p build && /opt/conforma/bin/conforma check --strict src/engine/main.conforma \
 && /opt/conforma/bin/conforma build src/engine/main.conforma -o build/meaning
COPY --from=language /en.grammar /en.words build/

FROM scratch AS tools
COPY --from=engine-build /app/build/meaning /app/build/en.grammar /app/build/en.words /

# The engine's tests: the modules checked one by one (tests/engine/engine_test.conforma against its .expected), the executable as a user
# runs it (tests/cli.sh), on the built-in texts and the FineWeb-Edu samples, and everything it goes by found through its one index
# (tests/index_test.mjs, the report in out/index.txt).
FROM engine-build AS test-build
COPY tests/engine/ tests/engine/
RUN /opt/conforma/bin/conforma build tests/engine/engine_test.conforma -o build/engine_test
FROM test-build AS test-run
COPY tests/cli.sh tests/index_test.mjs tests/part.mjs tests/
COPY tests/texts/ tests/texts/
COPY --from=fineweb / tests/fineweb/
RUN mkdir -p /out \
 && { build/engine_test > /out/engine_test.txt 2>&1; s=$?; cat /out/engine_test.txt; [ $s -eq 0 ]; } \
 && diff -u tests/engine/engine_test.expected /out/engine_test.txt \
 && { sh tests/cli.sh build/meaning > /out/cli.txt 2>&1; s=$?; cat /out/cli.txt; [ $s -eq 0 ]; } \
 && { node tests/index_test.mjs build/meaning build tests/texts/world.txt tests/texts/second.txt > /out/index.txt 2>&1; s=$?; cat /out/index.txt; [ $s -eq 0 ]; }
FROM scratch AS test
COPY --from=test-run /out/ /

# Which lines of the engine its tests run: the executable, the engine's tests and the library built once more to count them
# (`conforma build --lines` with a compiler that counts, read by gcov: tests/coverage.mjs), then run on tests/engine, tests/cli.sh and
# the development sentences and the checks of tests/quality. It fails when fewer than 95 of 100 lines of src/engine run; the report is
# out/coverage.md.
FROM conforma AS coverage-build
COPY src/engine/ src/engine/
COPY tests/engine/ tests/engine/
RUN mkdir -p build /counts/meaning /counts/engine_test /counts/lib \
 && printf '#!/bin/sh\nexec g++ "$@" -O1 --coverage -fprofile-update=atomic -fprofile-abs-path -dumpdir "$COUNTS/"\n' > /counting && chmod +x /counting \
 && printf '%s\n' 'meaning src/engine/main.conforma' 'engine_test tests/engine/engine_test.conforma' 'lib --lib src/engine/lib.conforma' \
    | xargs -P 3 -I{} sh -c 'set -- {}; name=$1; shift; COUNTS=/counts/$name CXX=/counting /opt/conforma/bin/conforma build --lines "$@" -o build/$name' \
 && g++ -O1 --coverage -Ibuild tests/engine/lib_test.cpp build/lib.a -o build/lib_test -pthread
FROM coverage-build AS coverage-run
COPY --from=language /en.grammar /en.words build/
COPY --from=language /en.grammar /en.words /
COPY tests/coverage.mjs tests/cli.sh tests/part.mjs tests/
COPY tests/texts/ tests/texts/
COPY tests/quality/ tests/quality/
COPY --from=fineweb /rows.json /large.json tests/fineweb/
# At once, each program with one thread, as threads that count wait for one another's counts; the checks are read by a grammar file of
# their own, as tests/cli.sh takes the one beside the executable away for a while. The development sentences are read as one text.
RUN mkdir -p /out && printf '#!/bin/sh\n[ "$1" = --threads ] || set -- --threads 1 "$@"\nexec /app/build/meaning "$@"\n' > build/counted \
 && chmod +x build/counted \
 && awk '/^== / { print ""; next } !/^[+~#] /' tests/quality/fineweb.txt > /sentences.txt \
 && printf '%s\n' 'build/engine_test' 'build/lib_test build/en.grammar build/en.words tests/texts/world.txt tests/texts/second.txt' 'sh tests/cli.sh build/counted' \
      'env MEANING_GRAMMAR=/en.grammar node tests/quality/score.mjs build/meaning tests/quality --checks' \
      'env MEANING_GRAMMAR=/en.grammar build/counted --repo /sentences put /sentences.txt' \
    | xargs -P 4 -I{} sh -c 'o=$(mktemp); {} > "$o" 2>&1 || { cat "$o"; echo "FAIL {}"; exit 1; }' \
 && node tests/coverage.mjs 95 /out /counts/meaning /counts/engine_test /counts/lib
FROM scratch AS coverage
COPY --from=coverage-run /out/ /

# The quality gate (tests/quality, see its README.md): the executable measured on three gold sets of FineWeb-Edu sentences, one
# of them read in whole documents (precision and recall of the facts read), and on constructed checks (what is read, what
# follows, what is found), and by the backtest, which writes sentences from facts with the nouns and verbs of WordNet and reads them
# back; as a report in Markdown (/quality.md). It fails when a number falls below tests/quality/baseline.txt or a check fails,
# and every deploy and release waits for it (.github/workflows/pages.yml). WordNet 3.1's database files, which the npm package
# wordnet-db carries unchanged, are pinned by the SHA-256 of its archive.
FROM toolchain AS wordnet
ADD --checksum=sha256:9b93831ae01771d02f360c1ebf3fe415ed2426a31f2201cb0943025c7403e79a \
    https://registry.npmjs.org/wordnet-db/-/wordnet-db-3.1.14.tgz /wordnet.tgz
RUN mkdir -p /wordnet && tar -xzf /wordnet.tgz -C /wordnet --strip-components=2 package/dict
FROM engine-build AS quality-run
COPY tests/part.mjs tests/
COPY tests/quality/ tests/quality/
COPY --from=fineweb / tests/fineweb/
COPY --from=wordnet /wordnet/ /wordnet/
RUN mkdir -p /out && { node tests/quality/score.mjs build/meaning tests/quality tests/fineweb/larger.json /wordnet > /out/quality.md; s=$?; cat /out/quality.md; [ $s -eq 0 ]; }
FROM scratch AS quality
COPY --from=quality-run /out/ /

# ---------------------------------------------------------------- the page
# The engine as a WebAssembly library (`export def` in src/engine/lib.conforma): meaning-core.js and meaning-core.wasm.
FROM conforma AS wasm-build
COPY --from=conforma-wasm /wasm/libconforma.a /opt/conforma/lib/wasm/libconforma.a
COPY src/engine/ src/engine/
RUN mkdir -p build/wasm && /opt/conforma/bin/conforma build --target wasm --lib src/engine/lib.conforma -o build/wasm/meaning-core

# The library under Node.js through meaning.js, as the page calls it.
FROM wasm-build AS wasm-run
COPY --from=language /packed/ build/wasm/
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
COPY --from=language /packed/ /
COPY --from=fineweb /rows.json /large.jso[n] /fineweb/
COPY --from=pages /pages/ /
