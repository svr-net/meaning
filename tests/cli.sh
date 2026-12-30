#!/bin/sh
# The meaning executable as a user runs it: sources put and ingested into a store, every command, branches, signatures, a
# damaged file refused, the FineWeb-Edu samples streamed as rows, every fact kept, and no option that limits a file's size.
# It reads with the grammar MEANING_GRAMMAR names, else the one beside the executable the Dockerfile builds.
#   sh tests/cli.sh BUILD/meaning        (from the repository's root; the Dockerfile's test target runs it)
M=${1:?usage: sh tests/cli.sh MEANING}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
R="$T/store"
failed=0
ok() { echo "ok $1"; }
bad() { echo "FAIL $1"; failed=1; }
# has NAME TEXT PATTERN: TEXT holds the fixed string PATTERN
has() { if printf '%s\n' "$2" | grep -qF -- "$3"; then ok "$1"; else bad "$1: no \"$3\" in:"; printf '%s\n' "$2" | sed 's/^/    /'; fi; }
lacks() { if printf '%s\n' "$2" | grep -qF -- "$3"; then bad "$1: \"$3\" in:"; printf '%s\n' "$2" | sed 's/^/    /'; else ok "$1"; fi; }
size() { wc -c < "$1" | tr -d ' '; }

out=$("$M" version); has "version" "$out" "meaning 11.0.0, program format 8, reading by the English link grammar"
has "math: the CPU when the host chose none" "$out" "math cpu"
# The engine's kernels on the math backend the host chose in CONFORMA_MATH (Conforma's chains, each taking the first of its
# levels that is there): the level is named, and the program file and the answers are the CPU's.
"$M" --repo "$T/cpu" put tests/texts/world.txt > /dev/null
for math in shared gpu qpu; do
  out=$(CONFORMA_MATH=$math "$M" version); has "math $math: the level that ran" "$out" "math $math"
  CONFORMA_MATH=$math "$M" --repo "$T/$math" put tests/texts/world.txt > /dev/null
  if [ "$math" = qpu ]; then
    # The QPU's circuit gives a dot product digits of its own (a few units of 2^-52 of the lengths' product), so the space
    # stored with the program differs in its last digits: the facts are the CPU's, and the file, read on the CPU, answers
    # as the CPU's does.
    "$M" --repo "$T/cpu" facts > "$T/cpu.txt"; "$M" --repo "$T/qpu" facts > "$T/on.txt"
    if cmp -s "$T/cpu.txt" "$T/on.txt"; then ok "math qpu: the facts are the CPU's"; else bad "math qpu: the facts differ from the CPU's"; fi
    "$M" --repo "$T/cpu" ask dog > "$T/cpu.txt"; "$M" --repo "$T/qpu" ask dog > "$T/on.txt"
    if cmp -s "$T/cpu.txt" "$T/on.txt"; then ok "math qpu: its file, read on the CPU, answers as the CPU's"; else bad "math qpu: its file, read on the CPU, answers otherwise"; fi
  elif cmp -s "$T/cpu/main.meaning" "$T/$math/main.meaning"; then ok "math $math: the same program file"; else bad "math $math: the program file differs from the CPU's"; fi
  for q in "ask poodle" "ask dog" "ask mammal" "path poodle animal" "findings"; do
    # shellcheck disable=SC2086
    CONFORMA_MATH=$math "$M" --repo "$T/$math" $q > "$T/on.txt" 2>&1; "$M" --repo "$T/cpu" $q > "$T/cpu.txt" 2>&1
    if cmp -s "$T/cpu.txt" "$T/on.txt"; then ok "math $math: $q as on the CPU"; else bad "math $math: $q differs from the CPU's"; diff "$T/cpu.txt" "$T/on.txt" | head -5; fi
  done
done
out=$(CONFORMA_MATH=nowhere "$M" version 2>&1); has "math: a backend that is not there is refused" "$out" "no math backend named \`nowhere\`"
out=$("$M" --repo "$R" put tests/texts/world.txt); has "put" "$out" "wrote $R/main.meaning"
sha=$(sha1sum tests/texts/world.txt | cut -c1-40)
out=$("$M" --repo "$R" sources); has "provenance: the source is its SHA-1" "$out" "$sha"
out=$("$M" --repo "$R" info); has "info" "$out" "facts      " ; has "info: first version" "$out" "previous   none"
out=$("$M" --repo "$R" facts); has "facts" "$out" "poodle be dog	$(echo $sha | cut -c1-12):"
has "facts: a verb's oblique, as the grammar joins them" "$out" "Marie Curie be born in Warsaw"
lacks "facts: no text" "$out" "Remarkably"
out=$("$M" --repo "$R" ask poodle); has "ask: follows" "$out" "poodle be animal"; has "ask: is" "$out" "is         dog"; has "ask: by way of" "$out" "poodle be animal, by way of dog, mammal"
out=$("$M" --repo "$R" path "Marie Curie" Europe); has "path" "$out" "Poland be located in Europe"
out=$("$M" --repo "$R" impact Poland); has "impact" "$out" "Warsaw"
out=$("$M" --repo "$R" like dog); has "like: the names near it, and what is said of both" "$out" "    dolphin   both: be mammal"
out=$("$M" --repo "$R" find "?" "is born in" Warsaw); has "find: who it is said of" "$out" "Marie Curie be born in Warsaw"
out=$("$M" --repo "$R" find "Marie Curie" "born in" 1860..1870); has "find: a stretch of years" "$out" "Marie Curie be born in 1867"
out=$("$M" --repo "$R" find "Marie Curie" "is born in" 1700..1800); has "find: nothing says so" "$out" "nothing says so"
if "$M" --repo "$R" find Atlantis "is born in" "?" > /dev/null 2>&1; then bad "find: an unknown name is an error"; else ok "find: an unknown name is an error"; fi
out=$("$M" --repo "$R" space mammal); has "space: mammal's sphere" "$out" "	mammal	"; has "space: what it holds" "$out" "entries	"
has "space: the kinds of link are a world of the same space" "$out" "	kind of link	world	0	"
out=$("$M" --repo "$R" findings); has "findings: figures" "$out" "figures differ	Paris population of be 2100000"
has "findings: denied" "$out" "denied, yet follows	shark not be mammal"
out=$("$M" --repo "$R" entities 3); has "entities" "$out" "	"
out=$("$M" --repo "$R" verify); has "verify" "$out" "ok: "
out=$("$M" --repo "$R" --branch nothing ask poodle 2>&1); has "a branch nothing was put into says what to do" "$out" "put a text or a file into its branch first"
if "$M" --repo "$R" ask Atlantis > /dev/null 2>&1; then bad "an unknown name is an error"; else ok "an unknown name is an error"; fi

# The words that read the sources, kept in the store once under their SHA-256 and named by each source; a source can be read by words the
# store keeps, chosen by their SHA-256, and without words beside the grammar, by those that read the branch's last source. The grammar
# is Conforma's and in no store.
G=${MEANING_GRAMMAR:-/app/build/en.grammar}
W=${G%.grammar}.words
w=$(sha256sum "$W" | cut -c1-64)
if cmp -s "$W" "$R/$w.words"; then ok "words: kept in the store under their SHA-256"; else bad "words: $R/$w.words are not those read with"; fi
out=$("$M" --repo "$R" sources); has "words: the source names the words that read it" "$out" "$sha	$(size tests/texts/world.txt)	$w"
out=$("$M" --repo "$R" info); has "words: info names them" "$out" "read by    $w (1 source)"
out=$("$M" --repo "$R" verify); has "words: verify finds them kept" "$out" "words $w: kept in the store"
out=$("$M" --repo "$R" --branch chosen put --words "$w" tests/texts/world.txt); has "words: put with words the store keeps" "$out" "wrote $R/chosen.meaning"
out=$("$M" --repo "$R" --branch chosen sources); has "words: the chosen words are named" "$out" "$w"
if "$M" --repo "$R" --branch chosen put --words "$(printf '%064d' 0)" tests/texts/world.txt > "$T/g.txt" 2>&1; then bad "words: some the store does not keep are refused"
else has "words: some the store does not keep are refused" "$(cat "$T/g.txt")" "the store holds no words"; fi
if "$M" --repo "$R" --branch chosen put --words abc tests/texts/world.txt > "$T/g.txt" 2>&1; then bad "words: --words takes a SHA-256"
else has "words: --words takes a SHA-256" "$(cat "$T/g.txt")" "64 hexadecimal digits"; fi
n=$(ls "$R"/*.words | wc -l | tr -d ' ')
if [ "$n" = 1 ]; then ok "words: kept once, however many sources they read"; else bad "words: $n files of words in the store"; fi
# without words beside the grammar, those the store keeps read the next source
mkdir "$T/alone"
cp "$G" "$T/alone/en.grammar"
out=$(MEANING_GRAMMAR="$T/alone/en.grammar" "$M" --repo "$R" --branch chosen put tests/texts/world.txt 2>&1); has "words: without any installed, the store's read" "$out" "wrote $R/chosen.meaning"
out=$(MEANING_GRAMMAR="$T/alone/en.grammar" "$M" --repo "$R" ask poodle 2>&1); has "words: without any installed, a question asks the store's" "$out" "poodle be animal"
out=$(MEANING_GRAMMAR="$T/nowhere.grammar" "$M" --repo "$R" put tests/texts/world.txt 2>&1); has "grammar: none installed is an error" "$out" "no grammar at"
# words whose bytes are not what their name says are found by verify; and what a release before kept, a grammar, is told of as one
cp -r "$R" "$T/bad-store"
printf 'x' >> "$T/bad-store/$w.words"
out=$("$M" --repo "$T/bad-store" verify); has "words: changed ones are found" "$out" "words $w: $T/bad-store/$w.words: its bytes are not those its name says"
mv "$T/bad-store/$w.words" "$T/bad-store/$w.grammar"
out=$("$M" --repo "$T/bad-store" verify); has "words: a grammar of a release before is told of as one" "$out" "grammar $w: "
# a grammar is read by the words made with it and by no others
mkdir "$T/apart"
cp "$G" "$T/apart/en.grammar"
if MEANING_GRAMMAR="$T/apart/en.grammar" "$M" --repo "$T/none" put tests/texts/world.txt > "$T/g.txt" 2>&1; then bad "words: a grammar without its words is refused"
else has "words: a grammar without its words is refused" "$(cat "$T/g.txt")" "no words at $T/apart/en.words"; fi
{ cat "$W"; printf 'x'; } > "$T/apart/en.words"
if MEANING_GRAMMAR="$T/apart/en.grammar" "$M" --repo "$T/none" put tests/texts/world.txt > "$T/g.txt" 2>&1; then bad "words: damaged ones are refused"
else ok "words: damaged ones are refused"; cat "$T/g.txt"; fi

# serve: the program read once and all of it put in the space, then each question of the standard input answered from there, as
# the command alone answers it from the part it puts in, each answer ended by a line ".", and read while the input is still open
printf 'ask\tMarie Curie\nask\tpoodle\t5\nimpact\tPoland\npath\tMarie Curie\tEurope\nfindings\nspace\nspace\tmammal\nask\tAtlantis\nask\tMarie Curie\nfind\t?\tis born in\tWarsaw\nlike\tdog\nlike\tdog\t1\n' \
  | "$M" --repo "$R" serve > "$T/served.txt" 2>&1
awk -v dir="$T" 'BEGIN { n = 1; f = dir "/answer.1" } /^\.$/ { close(f); n++; f = dir "/answer." n; next } { print > f }' "$T/served.txt"
same() { if [ "$2" = "$(cat "$T/answer.$1")" ]; then ok "serve: $3"; else bad "serve: $3:"; sed 's/^/    /' "$T/answer.$1"; fi; }
same 1 "$("$M" --repo "$R" ask "Marie Curie")" "ask answers as the command does"
same 2 "$("$M" --repo "$R" ask poodle --limit 5)" "ask with a limit"
same 3 "$("$M" --repo "$R" impact Poland)" "impact"
same 4 "$("$M" --repo "$R" path "Marie Curie" Europe)" "path"
same 5 "$("$M" --repo "$R" findings)" "findings"
same 6 "$("$M" --repo "$R" space)" "the whole space"
drawn() { grep "^sphere" | cut -f 3-5; }   # each sphere's world, what it is called, and how many hold it
if [ -s "$T/answer.7" ] && [ "$("$M" --repo "$R" space mammal | drawn)" = "$(drawn < "$T/answer.7")" ]; then ok "serve: a name's spheres"; else bad "serve: a name's spheres"; fi
if [ "$(grep "^entries" "$T/answer.7")" = "$(grep "^entries" "$T/answer.6")" ]; then ok "serve: all of the program is in the space, whatever is asked"; else bad "serve: all of the program is in the space, whatever is asked"; fi
has "serve: an unknown name is an error, and serving goes on" "$(cat "$T/answer.8")" "error: "
same 9 "$("$M" --repo "$R" ask "Marie Curie")" "the next question after an error"
same 10 "$("$M" --repo "$R" find "?" "is born in" Warsaw)" "find"
same 11 "$("$M" --repo "$R" like dog)" "like"
same 12 "$("$M" --repo "$R" like dog --limit 1)" "like with a limit"
mkfifo "$T/questions"
"$M" --repo "$R" serve < "$T/questions" > "$T/live.txt" 2>&1 &
serving=$!
exec 3> "$T/questions"
printf 'ask\tpoodle\n' >&3
waited=0
until grep -qxF "." "$T/live.txt" 2> /dev/null || [ "$waited" -ge 300 ]; do sleep 0.1; waited=$((waited + 1)); done
has "serve: an answer is out while the input is still open" "$(cat "$T/live.txt")" "is         dog"
exec 3>&-
wait "$serving"

# a second source: a new version that names the first
d1=$("$M" --repo "$R" info | sed -n 's/^digest *//p')
"$M" --repo "$R" put < tests/texts/second.txt > /dev/null
out=$("$M" --repo "$R" info); has "versions chain" "$out" "previous   $d1"; has "two sources" "$out" "from 2 sources"
"$M" --repo "$R" put tests/texts/second.txt > /dev/null
out=$("$M" --repo "$R" info); has "a source read again is one source" "$out" "from 2 sources"

# sources put one after another, each a text: what follows takes one text, and what takes two is told apart; the same whether the
# sources were put into one branch or merged from two, and as `serve` answers it from the whole program
printf 'A neuron is a cell. A sheepdog is a dog. A dog is a pet.\n' > "$T/t1.txt"; printf 'A cell is a phone. Neurons send signals. A dog is a pet.\n' > "$T/t2.txt"
"$M" --repo "$T/texts" put "$T/t1.txt" > /dev/null; "$M" --repo "$T/texts" put "$T/t2.txt" > /dev/null
out=$("$M" --repo "$T/texts" ask neuron); has "texts: what takes two is told apart" "$out" "    neuron be phone, by way of [cell]"; lacks "texts: and does not follow" "$out" "  follows"
out=$("$M" --repo "$T/texts" ask sheepdog); has "texts: what one says follows" "$out" "    sheepdog be pet, by way of dog"
one=$(sha1sum "$T/t1.txt" | cut -c1-12); two=$(sha1sum "$T/t2.txt" | cut -c1-12)
out=$("$M" --repo "$T/texts" ask dog); has "texts: a fact is told at its place in each" "$out" "dog be pet	$one:41, $two:41"
"$M" --repo "$T/texts" --branch a put "$T/t1.txt" > /dev/null; "$M" --repo "$T/texts" --branch b put "$T/t2.txt" > /dev/null; "$M" --repo "$T/texts" --branch a merge b > /dev/null
if [ "$("$M" --repo "$T/texts" --branch a facts)" = "$("$M" --repo "$T/texts" facts)" ]; then ok "texts: a merge holds what putting both does"; else bad "texts: a merge holds what putting both does"; fi
printf 'ask\tneuron\nask\tdog\nfind\t?\tsend\t?\nimpact\tcell\n' | "$M" --repo "$T/texts" serve 2>&1 | grep . > "$T/texts.serve"
{ "$M" --repo "$T/texts" ask neuron; echo .; "$M" --repo "$T/texts" ask dog; echo .; "$M" --repo "$T/texts" find "?" send "?"; echo .; "$M" --repo "$T/texts" impact cell; echo .; } | grep . > "$T/texts.alone"
if cmp -s "$T/texts.serve" "$T/texts.alone"; then ok "texts: serve answers as the commands do"; else bad "texts: serve answers as the commands do"; diff "$T/texts.serve" "$T/texts.alone" | head -5; fi

# the store holds program files and the words that read their sources, named by their SHA-256, and nothing else
extra=$(ls -A "$R" | grep -v '\.meaning$' | grep -vE '^[0-9a-f]{64}\.words$' || true)
if [ -z "$extra" ]; then ok "the store holds only .meaning files and words, named by their SHA-256"; else bad "the store holds $extra"; fi

# branches
"$M" --repo "$R" branch side > /dev/null
"$M" --repo "$R" --branch side put tests/texts/world.txt > /dev/null
out=$("$M" --repo "$R" branches); has "branches" "$out" "* main"; has "branches: side" "$out" "  side"
"$M" --repo "$R" --branch other put tests/texts/second.txt > /dev/null
out=$("$M" --repo "$R" --branch side merge other); has "merge" "$out" "wrote $R/side.meaning"
"$M" --repo "$R" export "$T/main.meaning" > /dev/null
"$M" --repo "$R" --branch copy import "$T/main.meaning" > /dev/null
a=$("$M" --repo "$R" facts | sort); b=$("$M" --repo "$R" --branch copy facts | sort)
if [ "$a" = "$b" ]; then ok "export and import"; else bad "export and import"; fi
"$M" --repo "$R" delete-branch copy > /dev/null
out=$("$M" --repo "$R" branches); lacks "delete-branch" "$out" "copy"

# a damaged file is refused
cp "$R/main.meaning" "$T/bad.meaning"
n=$(size "$T/bad.meaning"); printf 'x' | dd of="$T/bad.meaning" bs=1 seek=$((n / 2)) conv=notrunc 2> /dev/null
if "$M" --file "$T/bad.meaning" verify > "$T/v.txt" 2>&1; then bad "verify refuses a damaged file"; else has "verify refuses a damaged file" "$(cat "$T/v.txt")" "damaged"; fi

# signatures
"$M" keygen "$T/key" > "$T/pub.txt"; pub=$(sed -n 's/^public //p' "$T/pub.txt")
if "$M" keygen "$T/key" > /dev/null 2>&1; then bad "keygen never writes over a file"; else ok "keygen never writes over a file"; fi
"$M" --repo "$R" --branch signed --key "$T/key" put tests/texts/world.txt > /dev/null
out=$("$M" --repo "$R" --branch signed --trust "$pub" info); has "signed and trusted" "$out" "signer     $pub (trusted)"
out=$("$M" --repo "$R" --branch signed info); has "signed, not trusted" "$out" "(not trusted)"

# no limit on a program's size: every fact read is kept, on a text of many distinct facts (2 MiB), and no option asks for a
# limit
awk 'BEGIN { srand(7); for (i = 0; i < 40000; i++) {
  printf "Town%d is located in Region%d. A kind%d is a kind%d. ", i, int(rand() * 900), i, int(rand() * 5000);
  if (i % 9 == 0) printf "\n" } }' > "$T/dense.txt"
"$M" --repo "$R" --branch every ingest --commit-bytes 1000000 "$T/dense.txt" > "$T/every.out"
out=$("$M" --repo "$R" --branch every info); lacks "no limit: every fact read is kept" "$out" "let go"
has "no limit: said so" "$out" "no limit: every fact read is kept"
out=$("$M" --repo "$R" --branch every verify); has "no limit: verify" "$out" "ok: "
out=$("$M" --repo "$R" --branch every sources); has "no limit: provenance" "$out" "$(sha1sum "$T/dense.txt" | cut -c1-40)"
if "$M" --repo "$R" --ratio 1000 info > "$T/r.txt" 2>&1; then bad "no option limits a file's size (--ratio)"
else has "no option limits a file's size (--ratio)" "$(cat "$T/r.txt")" "no command --ratio"; fi

# a branch that holds more than a section keeps sections (sections.conforma): files under their SHA-256, never rewritten, shared by the
# branches that hold them, and the same facts and answers as in one file
D="$T/sections"
# one text, whose steps from kind to kind lie far apart
awk 'BEGIN { srand(7); printf "Town1 was founded in 1867. "; for (i = 0; i < 4000; i++) { k = i * 7919 % 4000 + 1;
  printf "Town%d is located in Region%d. A kind%d is a kind%d. ", i, i * 31 % 900, k, int(rand() * k);
  if (i % 9 == 0) printf "\n" } }' > "$T/spread.txt"
"$M" --repo "$D" --branch every ingest "$T/spread.txt" > /dev/null
"$M" --repo "$D" ingest --section 200 "$T/spread.txt" > "$T/sections.out"
has "sections: told what was written" "$(cat "$T/sections.out")" " sections of "
kept=$(find "$D/sections" -name '*.section' | wc -l)
if [ "$kept" -gt 16 ] && [ "$(find "$D/sections" -name '*.index' | wc -l)" -eq $((kept / 16 + kept % 16)) ]; then ok "sections: each a file, sixteen listed by an index"; else bad "sections: $kept files"; fi
if [ -z "$(find "$D" -name '*.part' -o -name '*.making')" ]; then ok "sections: nothing half-made is left"; else bad "sections: half-made files are left"; fi
for f in $(find "$D/sections" -type f); do n=$(basename "$f"); [ "$(sha256sum "$f" | cut -c1-64)" = "${n%.*}" ] || bad "sections: $f is not what its name says"; done
"$M" --repo "$D" facts --fields | sort > "$T/in_sections"; "$M" --repo "$D" --branch every facts --fields | sort > "$T/in_one"
if [ -s "$T/in_one" ] && cmp -s "$T/in_sections" "$T/in_one"; then ok "sections: the same facts at the same places as in one file"; else bad "sections: the same facts at the same places as in one file"; fi
near=$(grep -o "Town1 is located in Region[0-9]*" "$T/spread.txt" | sed 's/.* //')
for q in "ask kind77" "ask kind3999" "ask Region5" "path Town1 $near" "path kind500 kind3998" "impact Region5 2" "find ? is_located_in Region5" "space kind77"; do
  set -- $(printf '%s' "$q"); [ "$1" = find ] && set -- find "?" "is located in" Region5
  cut=$("$M" --repo "$D" "$@"); whole=$("$M" --repo "$D" --branch every "$@")
  if [ -n "$whole" ] && [ "$cut" = "$whole" ]; then ok "sections: $q answers as in one file"; else bad "sections: $q answers as in one file"; fi
done
# the index finds the same entries, whichever file has them: a name, a kind of link and a year that only the first section says, a word; and all
entries() { grep -B1 -A1 '^  is ' | grep -v '^--'; }
for q in kind77 founded 1867 located -ness; do
  cut=$("$M" --repo "$D" index $q | entries); whole=$("$M" --repo "$D" --branch every index $q | entries)
  if [ -n "$whole" ] && [ "$cut" = "$whole" ]; then ok "sections: the index has $q as in one file"; else bad "sections: the index has $q as in one file: $cut"; fi
done
out=$("$M" --repo "$D" index); has "sections: every part of the index is found, over all files" "$out" "every one is found through the index"
out=$(printf 'ask\tkind77\nask\tRegion5\n' | "$M" --repo "$D" serve); has "sections: serve answers" "$out" "kind77 be "
out=$("$M" --repo "$D" verify); has "sections: verify reads each" "$out" "ok: section "; has "sections: and the index" "$out" "ok: index "
out=$("$M" --repo "$D" sources); has "sections: provenance" "$out" "$(sha1sum "$T/spread.txt" | cut -c1-40)"
out=$("$M" --repo "$D" facts 5); has "sections: the first facts, and how many more" "$out" " more"
"$M" --repo "$D" branch side > /dev/null; "$M" --repo "$D" --branch side put tests/texts/world.txt > /dev/null
if [ "$(find "$D/sections" -name '*.section' | wc -l)" -eq "$kept" ]; then ok "sections: a branch of a branch shares its sections"; else bad "sections: a branch of a branch shares its sections"; fi
"$M" --repo "$D" export "$T/sections.meaning" > /dev/null; "$M" --repo "$T/elsewhere" import "$T/sections.meaning" > /dev/null
if [ "$("$M" --repo "$T/elsewhere" facts --fields | sort | cmp - "$T/in_one" && echo same)" = same ]; then ok "sections: export and import"; else bad "sections: export and import"; fi
"$M" --repo "$D" delete-branch main > /dev/null
has "sections: tidy keeps what another branch names" "$("$M" --repo "$D" tidy)" "removed 0 files"
"$M" --repo "$D" delete-branch side > /dev/null
has "sections: tidy removes what none names" "$("$M" --repo "$D" tidy)" " 0 kept"
one=$(find "$T/elsewhere/sections" -name '*.section' | head -1); printf x >> "$one"
if "$M" --repo "$T/elsewhere" verify > "$T/v.txt" 2>&1; then bad "sections: a changed one is found"; else has "sections: a changed one is found" "$(cat "$T/v.txt")" "not those its name says"; fi

# what is asked wrongly is refused, with what is wrong with it, and what has no store or no such file is an error
refused() {   # NAME PATTERN ARGUMENT...
  name=$1; want=$2; shift 2
  if out=$("$M" --repo "$R" "$@" 2>&1 < /dev/null); then bad "refused: $name"; else has "refused: $name" "$out" "$want"; fi
}
refused "nothing asked" "usage: meaning"
refused "a command there is none of" "no command dance" dance
refused "a number that is none" "facts must be a positive number, not many" facts many
refused "a number below one" "facts must be a positive number, not 0" facts 0
refused "a branch name that is none" "not a branch name: .hidden" --branch .hidden info
refused "a branch from a name that is none" "not a branch name: a/b" branch new a/b
refused "a branch that is there" "branch side exists" branch side
refused "put of two sources" "put takes one source" put tests/texts/world.txt tests/texts/second.txt
refused "a source that is not there" "$T/none.txt" put "$T/none.txt"
refused "ask without a name" "ask NAME" ask
refused "find without its three" "find SUBJECT KIND OBJECT" find dog
refused "path without its two" "path A B" path dog
refused "impact without a name" "impact NAME" impact
refused "like without a name" "like NAME" like
refused "like of a name that is not there" "no name Atlantis" like Atlantis
refused "space of two names" "space [NAME]" space dog cat
refused "serve with an argument" "serve takes its questions on the standard input" serve dog
refused "branch without a name" "branch NAME [FROM]" branch
refused "delete-branch without a name" "delete-branch NAME" delete-branch
refused "merge without a name" "merge NAME" merge
printf 'abcd\n' > "$T/short.key"; refused "a key of another length" "a key file holds a seed of 32 bytes" --key "$T/short.key" info
printf 'wxyz\n' > "$T/no.key"; refused "a key that is not hexadecimal" "not hexadecimal: wxyz" --key "$T/no.key" info
printf 'not a program' > "$T/other.txt"; refused "import of what is no program" "$T/other.txt: " import "$T/other.txt"
out=$(printf 'dance\tdog\n\nask\tdog\n' | "$M" --repo "$R" serve 2>&1); has "serve: what is no question is an error, and serving goes on" "$out" "a question is ask, find, impact, like, findings, path, space or index"
has "serve: the question after it is answered" "$out" "dog be mammal"

# a program and a key by the standard streams, options of streaming, and a key written in capitals
"$M" --repo "$R" export > "$T/streamed.meaning"
if cmp -s "$T/streamed.meaning" "$R/main.meaning"; then ok "export to the standard output"; else bad "export to the standard output"; fi
"$M" --repo "$R" --branch streamed import - < "$T/streamed.meaning" > /dev/null
if [ "$("$M" --repo "$R" --branch streamed facts)" = "$("$M" --repo "$R" facts)" ]; then ok "import from the standard input"; else bad "import from the standard input"; fi
out=$("$M" keygen); has "keygen without a file prints both keys" "$out" "secret "; has "keygen: the public one" "$out" "public "
tr 'a-f' 'A-F' < "$T/key" > "$T/key.capitals"
"$M" --repo "$R" --branch capitals --key "$T/key.capitals" put tests/texts/world.txt > /dev/null
out=$("$M" --repo "$R" --branch capitals --trust "$pub" info); has "a key in capitals is the same key" "$out" "signer     $pub (trusted)"
out=$("$M" --repo "$T/options" ingest --commit-bytes 100 --max-segment 1000 --batch 2 --section 100000 tests/texts/world.txt tests/texts/second.txt)
has "ingest: the options of streaming" "$out" "wrote $T/options/main.meaning"
out=$("$M" --repo "$T/options" info); has "ingest: a version on the way, which the last one names" "$out" "from 2 sources"; lacks "ingest: and names" "$out" "previous   none"
if [ "$("$M" --repo "$T/options" facts | cut -f1 | sort -u)" = "$("$M" --repo "$R" facts | cut -f1 | sort -u)" ]; then ok "ingest: the facts are those read without them"; else bad "ingest: the facts are those read without them"; fi
out=$("$M" --repo "$R" facts --fields 3); if [ "$(printf '%s\n' "$out" | awk -F'\t' 'NF == 7' | wc -l)" -eq 3 ]; then ok "facts --fields: as many as asked"; else bad "facts --fields: as many as asked"; fi

# FineWeb-Edu samples, streamed as datasets-server answers (when the build was given them)
sample() { [ -f "$1" ] && [ "$(size "$1")" -ge 100 ]; }
for f in tests/fineweb/rows.json tests/fineweb/large.json; do
  if ! sample "$f"; then echo "skip $f: no sample in this build (make fineweb-cache)"; continue; fi
  out=$("$M" --repo "$R" --branch fineweb ingest --rows "$f"); has "rows: $f" "$out" "wrote $R/fineweb.meaning"
done
if [ -f "$R/fineweb.meaning" ]; then
  out=$("$M" --repo "$R" --branch fineweb verify); has "fineweb: verify" "$out" "ok: "
  "$M" --repo "$R" --branch fineweb info
fi
# The same facts, to the byte of the file, whether one thread reads a long document's parts or all do
if sample tests/fineweb/large.json; then
  "$M" --repo "$T/threads" --branch all ingest --rows tests/fineweb/large.json > /dev/null
  "$M" --threads 1 --repo "$T/threads" --branch one ingest --rows tests/fineweb/large.json > /dev/null
  if cmp -s "$T/threads/all.meaning" "$T/threads/one.meaning"; then ok "large: one thread reads what all do"; else bad "large: one thread reads what all do"; fi
fi
# Whole documents of 449 to 641 KB, some with lines of 250 KB: all of what is said is kept, at a place in the file, and questions are
# answered the same from the whole program (serve) and from the part a command takes
f=tests/fineweb/larger.json
if ! sample "$f"; then echo "skip $f: no sample in this build (make fineweb-cache)"; else
  L="$T/larger"
  out=$("$M" --repo "$L" ingest --rows "$f"); lacks "larger: every fact read is kept" "$out" "let go"
  printf '%s\n' "$out" | tail -1 | cut -d: -f2-
  out=$("$M" --repo "$L" verify); has "larger: verify" "$out" "ok: "
  out=$("$M" --repo "$L" index); has "larger: every part of the index is found" "$out" "every one is found through the index"
  "$M" --repo "$L" facts --fields > "$T/larger.facts"
  bytes=$("$M" --repo "$L" sources | cut -f3)
  if awk -F'\t' -v n="$bytes" 'NF == 7 { k++; sub(/.*:/, "", $7); if ($7 + 0 >= n + 0) far++ } END { exit !(k > 60000 && n > 3000000 && !far) }' "$T/larger.facts"; then
    ok "larger: each fact at a place in the file"; else bad "larger: each fact at a place in the file ($bytes bytes, $(wc -l < "$T/larger.facts") facts)"; fi
  # six names from all over the file, and what their facts join
  awk -F'\t' 'NF == 7 && NR % 12000 == 6000 { print $1 "\t" $6 }' "$T/larger.facts" > "$T/larger.names"
  while IFS="$(printf '\t')" read -r a b; do
    printf 'ask\t%s\nfind\t%s\t?\t%s\nimpact\t%s\t2\n' "$a" "$a" "$b" "$b"
    "$M" --repo "$L" ask "$a" >> "$T/larger.alone" 2>&1
    "$M" --repo "$L" find "$a" '?' "$b" >> "$T/larger.alone" 2>&1
    "$M" --repo "$L" impact "$b" 2 >> "$T/larger.alone" 2>&1
  done < "$T/larger.names" > "$T/larger.questions"
  "$M" --repo "$L" serve < "$T/larger.questions" 2>&1 | grep -v '^\.$' | grep . > "$T/larger.serve"
  grep . "$T/larger.alone" > "$T/larger.parts"
  if [ "$(wc -l < "$T/larger.questions")" -ge 18 ] && cmp -s "$T/larger.serve" "$T/larger.parts"; then ok "larger: serve answers as the commands do"
  else bad "larger: serve answers as the commands do"; diff "$T/larger.serve" "$T/larger.parts" | head -5; fi
fi
exit $failed
