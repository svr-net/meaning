#!/bin/sh
# The meaning executable as a user runs it: sources put and ingested into a store, every command, branches, signatures, a
# damaged file refused, the FineWeb-Edu samples streamed as rows, every fact kept, and no option that limits a file's size.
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

out=$("$M" version); has "version" "$out" "meaning 4.8.0, program format 3"
out=$("$M" --repo "$R" put tests/texts/world.txt); has "put" "$out" "wrote $R/main.meaning"
sha=$(sha1sum tests/texts/world.txt | cut -c1-40)
out=$("$M" --repo "$R" sources); has "provenance: the source is its SHA-1" "$out" "$sha"
out=$("$M" --repo "$R" info); has "info" "$out" "facts      " ; has "info: first version" "$out" "previous   none"
out=$("$M" --repo "$R" facts); has "facts" "$out" "poodle is_a dog	$(echo $sha | cut -c1-12):"
lacks "facts: no text" "$out" "Remarkably"
out=$("$M" --repo "$R" ask "Marie Curie"); has "ask: follows" "$out" "Marie Curie born_in Poland"
out=$("$M" --repo "$R" ask poodle); has "ask: is" "$out" "is         dog"
out=$("$M" --repo "$R" path "Marie Curie" Europe); has "path" "$out" "Poland located_in Europe"
out=$("$M" --repo "$R" impact Poland); has "impact" "$out" "Warsaw"
out=$("$M" --repo "$R" space Poland); has "space: Poland's sphere" "$out" "	Poland	"; has "space: the search graph" "$out" "layers	"
out=$("$M" --repo "$R" findings); has "findings: figures" "$out" "figures differ"; has "findings: apart" "$out" "placed apart"
has "findings: denied" "$out" "denied, yet follows	shark not is_a mammal"
out=$("$M" --repo "$R" entities 3); has "entities" "$out" "	"
out=$("$M" --repo "$R" verify); has "verify" "$out" "ok: "
if "$M" --repo "$R" ask Atlantis > /dev/null 2>&1; then bad "an unknown name is an error"; else ok "an unknown name is an error"; fi

# serve: the program read once, then each question of the standard input answered, as the command alone answers it,
# each answer ended by a line ".", and read while the input is still open
printf 'ask\tMarie Curie\nask\tpoodle\t5\nimpact\tPoland\npath\tMarie Curie\tEurope\nfindings\nspace\nspace\tPoland\nask\tAtlantis\nask\tMarie Curie\n' \
  | "$M" --repo "$R" serve > "$T/served.txt" 2>&1
awk -v dir="$T" 'BEGIN { n = 1; f = dir "/answer.1" } /^\.$/ { close(f); n++; f = dir "/answer." n; next } { print > f }' "$T/served.txt"
same() { if [ "$2" = "$(cat "$T/answer.$1")" ]; then ok "serve: $3"; else bad "serve: $3:"; sed 's/^/    /' "$T/answer.$1"; fi; }
same 1 "$("$M" --repo "$R" ask "Marie Curie")" "ask answers as the command does"
same 2 "$("$M" --repo "$R" ask poodle --limit 5)" "ask with a limit"
same 3 "$("$M" --repo "$R" impact Poland)" "impact"
same 4 "$("$M" --repo "$R" path "Marie Curie" Europe)" "path"
same 5 "$("$M" --repo "$R" findings)" "findings"
same 6 "$("$M" --repo "$R" space)" "the whole space"
same 7 "$("$M" --repo "$R" space Poland)" "a name's space"
has "serve: an unknown name is an error, and serving goes on" "$(cat "$T/answer.8")" "error: "
same 9 "$("$M" --repo "$R" ask "Marie Curie")" "the next question after an error"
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

# the store holds only program files
extra=$(ls -A "$R" | grep -v '\.meaning$' || true)
if [ -z "$extra" ]; then ok "the store holds only .meaning files"; else bad "the store holds $extra"; fi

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

# no limit on a program's size: every fact read is kept, on a text of many distinct facts (8 MiB), and no option asks for a
# limit
awk 'BEGIN { srand(7); for (i = 0; i < 160000; i++) {
  printf "Town%d is located in Region%d. A kind%d is a kind%d. ", i, int(rand() * 900), i, int(rand() * 5000);
  if (i % 9 == 0) printf "\n" } }' > "$T/dense.txt"
"$M" --repo "$R" --branch every ingest --commit-bytes 4000000 "$T/dense.txt" > "$T/every.out"
out=$("$M" --repo "$R" --branch every info); has "no limit: every fact read is kept" "$out" "(0 let go)"
has "no limit: said so" "$out" "no limit: every fact read is kept"
out=$("$M" --repo "$R" --branch every verify); has "no limit: verify" "$out" "ok: "
out=$("$M" --repo "$R" --branch every sources); has "no limit: provenance" "$out" "$(sha1sum "$T/dense.txt" | cut -c1-40)"
if "$M" --repo "$R" --ratio 1000 info > "$T/r.txt" 2>&1; then bad "no option limits a file's size (--ratio)"
else has "no option limits a file's size (--ratio)" "$(cat "$T/r.txt")" "no command --ratio"; fi

# FineWeb-Edu samples, streamed as datasets-server answers (when the build was given them)
for f in tests/fineweb/rows.json tests/fineweb/large.json; do
  if [ "$(size "$f")" -lt 100 ]; then echo "skip $f: no sample in this build (make fineweb-cache)"; continue; fi
  out=$("$M" --repo "$R" --branch fineweb ingest --rows "$f"); has "rows: $f" "$out" "wrote $R/fineweb.meaning"
done
if [ -f "$R/fineweb.meaning" ]; then
  out=$("$M" --repo "$R" --branch fineweb verify); has "fineweb: verify" "$out" "ok: "
  "$M" --repo "$R" --branch fineweb info
fi
exit $failed
