#!/bin/sh
# The meaning executable as a user runs it: sources put and ingested into a store, every command, branches, signatures, a
# damaged file refused, the FineWeb-Edu samples streamed as rows, every fact kept by default, and a 1/1000 budget when asked for.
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

out=$("$M" version); has "version" "$out" "meaning 4.5.0, program format 2"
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

# no budget by default: every fact read is kept; a budget when asked for: a thousandth of the text, on a text of many
# distinct facts (8 MiB)
awk 'BEGIN { srand(7); for (i = 0; i < 160000; i++) {
  printf "Town%d is located in Region%d. A kind%d is a kind%d. ", i, int(rand() * 900), i, int(rand() * 5000);
  if (i % 9 == 0) printf "\n" } }' > "$T/dense.txt"
tb=$(size "$T/dense.txt")
"$M" --repo "$R" --branch every ingest --commit-bytes 4000000 "$T/dense.txt" > "$T/every.out"
out=$("$M" --repo "$R" --branch every info); has "no budget: every fact read is kept" "$out" "(0 let go)"
has "no budget: said so" "$out" "no budget: every fact read is kept"
out=$("$M" --repo "$R" --branch every verify); has "no budget: verify" "$out" "ok: "
"$M" --repo "$R" --ratio 1000 --branch dense ingest --commit-bytes 4000000 "$T/dense.txt" > "$T/dense.out"
fb=$(size "$R/dense.meaning"); budget=$((tb / 1000))
if [ "$fb" -le "$budget" ]; then ok "1/1000: $fb bytes for $tb bytes of text"; else bad "1/1000: $fb bytes for $tb bytes of text (budget $budget)"; fi
out=$("$M" --repo "$R" --branch dense verify); has "dense: verify" "$out" "ok: "
# read in two halves (two ingests) or whole: the same SHA-1 for each source, and within the budget each time
out=$("$M" --repo "$R" --branch dense sources); has "dense: provenance" "$out" "$(sha1sum "$T/dense.txt" | cut -c1-40)"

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
