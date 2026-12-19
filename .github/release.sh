#!/bin/sh
# Releases each version of the release constant (RELEASE in src/engine/program.conforma) that has no GitHub release yet, oldest
# first, the current one marked latest, each titled "Meaning <version>" with notes GitHub generates from the merged pull
# requests. A version that already has a release is left alone, so running it again changes nothing. The release job in
# .github/workflows/pages.yml runs it after a push to the default branch is built, deployed and passes e2e; with --plan it only
# prints what it would do (the release-plan job, on PRs). Needs the whole history (checkout with fetch-depth: 0) and gh with
# GH_TOKEN. Everything goes through the REST API (a release made there makes its tag), so nothing is pushed; {owner}/{repo} is
# this checkout's repository (or GH_REPO).
#
# Where each release goes: the current version is tagged v<version> on this commit, the green one just deployed. An older
# version is released only on its tag v<version> once a person has pushed it: the workflow's token may not make a tag on an
# older commit, whose workflow files differ from the current ones (that needs the workflows permission, which GITHUB_TOKEN can
# never have), so the job prints the commands that tag the commit that first set that version instead.
set -eu
plan=false
[ "${1:-}" = "--plan" ] && plan=true
version() { sed -n 's/^const RELEASE: String = "\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)";.*/\1/p'; }
# 0 if the API path exists, 1 if GitHub answers 404; any other answer stops the script.
exists() {
  if out=$(gh api "repos/{owner}/{repo}/$1" --jq .url 2>&1); then return 0; fi
  case "$out" in *"HTTP 404"*) return 1 ;; esac
  echo "release: cannot read $1: $out"
  exit 1
}
head=$(git rev-parse HEAD)
current=$(version < src/engine/program.conforma)
[ -n "$current" ] || { echo "release: no RELEASE = \"x.y.z\" in src/engine/program.conforma"; exit 1; }
echo "release: current version $current, this commit $head"
seen=" "
for c in $(git log --reverse --format=%H -G 'RELEASE: String = "' HEAD -- src/engine/program.conforma); do
  v=$(git show "$c:src/engine/program.conforma" | version)
  [ -n "$v" ] || continue
  case "$seen" in *" $v "*) continue ;; esac  # a version set again later keeps the commit that first set it
  seen="$seen$v "
  if exists "releases/tags/v$v"; then echo "v$v: released already"; continue; fi
  latest=false
  [ "$v" = "$current" ] && latest=true
  if exists "git/ref/tags/v$v"; then at="" where="its existing tag"
  elif [ "$v" = "$current" ]; then at=$head where="this commit $head"
  else
    echo "::notice title=v$v is not released::The workflow's token may not tag older commit $c, which first set $v. Tag it by hand (git fetch origin && git tag -a v$v $c -m \"Meaning $v\" && git push origin v$v); the next run on the default branch releases it."
    continue
  fi
  if $plan; then echo "v$v: would release on $where, latest: $latest"; continue; fi
  url=$(gh api -X POST "repos/{owner}/{repo}/releases" -f tag_name="v$v" ${at:+-f target_commitish="$at"} -f name="Meaning $v" \
    -F generate_release_notes=true -f make_latest="$latest" --jq .html_url)
  echo "v$v: released on $where, latest: $latest: $url"
done
