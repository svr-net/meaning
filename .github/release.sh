#!/bin/sh
# Releases each version of the release constant (kReleaseVersion in src/meaning.cpp) that has no GitHub release yet: the tag
# v<version> on the commit that first set that version, and a release titled "Meaning <version>" with notes GitHub generates
# from the merged pull requests, oldest version first, the current one marked latest. A version that already has a release is
# left alone, so running it again changes nothing. The release job in .github/workflows/pages.yml runs it after a push to the
# default branch is built, deployed and passes e2e; with --plan it only prints what it would do (the release-plan job, on PRs).
# Needs the whole history (checkout with fetch-depth: 0) and gh with GH_TOKEN. Everything goes through the REST API (a release
# made there makes its tag), so nothing is pushed; {owner}/{repo} is this checkout's repository (or GH_REPO).
set -eu
plan=false
[ "${1:-}" = "--plan" ] && plan=true
version() { sed -n 's/^constexpr const char\* kReleaseVersion = "\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)";.*/\1/p'; }
current=$(version < src/meaning.cpp)
[ -n "$current" ] || { echo "release: no kReleaseVersion = \"x.y.z\" in src/meaning.cpp"; exit 1; }
echo "release: current version $current"
seen=" "
for c in $(git log --reverse --format=%H -G 'kReleaseVersion = "' HEAD -- src/meaning.cpp); do
  v=$(git show "$c:src/meaning.cpp" | version)
  [ -n "$v" ] || continue
  case "$seen" in *" $v "*) continue ;; esac  # a version set again later keeps the commit that first set it
  seen="$seen$v "
  if out=$(gh api "repos/{owner}/{repo}/releases/tags/v$v" --jq .html_url 2>&1); then echo "v$v: released already ($out)"; continue; fi
  case "$out" in *"HTTP 404"*) ;; *) echo "v$v: cannot tell whether it is released: $out"; exit 1 ;; esac
  latest=false
  [ "$v" = "$current" ] && latest=true
  if $plan; then echo "v$v: would tag $c ($(git log -1 --format=%s "$c")) and release it, latest: $latest"; continue; fi
  url=$(gh api -X POST "repos/{owner}/{repo}/releases" -f tag_name="v$v" -f target_commitish="$c" -f name="Meaning $v" \
    -F generate_release_notes=true -f make_latest="$latest" --jq .html_url)
  echo "v$v: tagged $c and released, latest: $latest: $url"
done
