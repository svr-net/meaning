#!/bin/sh
# Releases each version of the release constant (RELEASE in src/engine/program.conforma) that has no GitHub release yet, oldest
# first, the current one marked latest, each titled "Meaning <version>" with notes GitHub generates from the merged pull
# requests. A version that already has a release is left alone, so running it again changes nothing. The release job in
# .github/workflows/pages.yml runs it after a push to the default branch is built, deployed and passes e2e; with --plan it only
# prints what it would do (the release-plan job, on PRs). Needs the whole history (checkout with fetch-depth: 0) and gh with
# GH_TOKEN. Everything goes through the REST API (a release made there makes its tag), so nothing is pushed; {owner}/{repo} is
# this checkout's repository (or GH_REPO).
#
# The quality report: with --report FILE (the quality job's quality.md), the current version's release carries it. Its
# notes start with the report's summary (what comes before its first "## "), and the whole report is attached as
# quality-<version>.md. Such a release is made as a draft, the report is attached to the draft, and then it is published: a
# published release of a repository with immutable releases takes no more files. A draft of the current version left by a
# run that stopped, made from this commit, gets what it lacks and is published; one from another commit stops the script.
#
# Where each release goes: the current version is tagged v<version> on this commit, the green one just deployed. An older
# version is released only on its tag v<version> once a person has pushed it: the workflow's token may not make a tag on an
# older commit, whose workflow files differ from the current ones (that needs the workflows permission, which GITHUB_TOKEN can
# never have), so the job prints the commands that tag the commit that first set that version instead.
set -eu
plan=false
report=""
while [ $# -gt 0 ]; do
  case "$1" in
    --plan) plan=true ;;
    --report) report=${2:?--report needs a file}; shift ;;
    *) echo "release: unknown argument $1"; exit 1 ;;
  esac
  shift
done
if [ -n "$report" ]; then
  [ -s "$report" ] || { echo "release: there is no quality report $report"; exit 1; }
  grep -q '^\*\*Gate: passed\.\*\*' "$report" || { echo "release: the quality report $report does not say the gate passed"; exit 1; }
  # files go to uploads.github.com, where {owner}/{repo} is not filled in: the repository is named by GH_REPO
  [ -n "${GH_REPO:-}" ] || { echo "release: --report needs GH_REPO (owner/repo)"; exit 1; }
fi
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
  if [ "$v" != "$current" ] || [ -z "$report" ]; then
    if $plan; then echo "v$v: would release on $where, latest: $latest"; continue; fi
    url=$(gh api -X POST "repos/{owner}/{repo}/releases" -f tag_name="v$v" ${at:+-f target_commitish="$at"} -f name="Meaning $v" \
      -F generate_release_notes=true -f make_latest="$latest" --jq .html_url)
    echo "v$v: released on $where, latest: $latest: $url"
    continue
  fi
  # the current version, with its quality report: a draft, the report attached, then published
  name="quality-$v.md"
  if $plan; then echo "v$v: would release on $where, latest: $latest, with $name ($(wc -c < "$report" | tr -d ' ') bytes)"; continue; fi
  draft=$(gh api "repos/{owner}/{repo}/releases?per_page=100" --jq "[.[] | select(.draft and .tag_name == \"v$v\")][0] | select(. != null) | \"\(.id) \(.target_commitish)\"")
  if [ -n "$draft" ]; then
    id=${draft%% *}
    made=${draft#* }
    if [ -n "$at" ] && [ "$made" != "$at" ]; then
      echo "v$v: a draft of it, from $made, is not published: publish or delete it on GitHub, then run this again"
      exit 1
    fi
    echo "v$v: a draft on this commit, not published yet"
  else
    summary=$(sed -n '/^## /q;p' "$report")
    id=$(gh api -X POST "repos/{owner}/{repo}/releases" -f tag_name="v$v" ${at:+-f target_commitish="$at"} -f name="Meaning $v" \
      -F generate_release_notes=true -F draft=true -f body="$summary" --jq .id)
    echo "v$v: a draft made on $where"
  fi
  held=$(gh api "repos/{owner}/{repo}/releases/$id/assets?per_page=100" --jq "[.[] | select(.name == \"$name\")][0].state // empty")
  case "$held" in
    "") gh api -X POST "https://uploads.github.com/repos/$GH_REPO/releases/$id/assets?name=$name" -H "Content-Type: text/markdown" \
          --input "$report" --jq .browser_download_url ;;
    uploaded) echo "v$v: holds $name already" ;;
    *) echo "v$v: the upload of $name did not end (its state is \"$held\"): delete that file from the draft and run this again"; exit 1 ;;
  esac
  url=$(gh api -X PATCH "repos/{owner}/{repo}/releases/$id" -F draft=false -f make_latest="$latest" --jq .html_url)
  echo "v$v: released on $where with $name, latest: $latest: $url"
done
