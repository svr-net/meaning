# Handover: how to continue the work

Written on 2026-12-18 and last edited on 2026-12-19, for whoever continues this work in a new session. `CLAUDE.md`
holds the owner's instructions and the specification; this file says where the work
stands in this repository and where the current work is being done.

**Keep this file current** when the state it describes changes.

## Where the current work is

The current work is not in this repository. It is the programming language **Conforma**,
in the repository `svr-net/conforma`. The owner's direction for it, in the owner's words:

- "Conforma should address the issues the meaning engine facing now not to enforce them.
  The idea is to develop programming language to provide basis to build on it. Address
  Conforma limitations to become modern non-scrpting  programming language with native
  aot capabilities."

So: Conforma is being made into the language this engine will be built on. Its rules are
in `svr-net/conforma`'s `CLAUDE.md`; its state and the ordered list of what comes next
are in `svr-net/conforma`'s `HANDOVER.md`. **Read those two files and continue there.**
A session that has only this repository attaches `svr-net/conforma` first.

The owner's words on 2026-12-19, about Conforma and this engine: "Yes the conforma
programmatic language will be back bone to svr-net/meaning and svr-net/synaptic engines.
First complete svr-net/conforma development so we can continue with the rest." And, after
Conforma's release 0.6.0: "COTRECTIONS: It will be parallel multidirectional map and set.
No more .synprog as Conforma has it's own binary format." So when this engine moves onto
Conforma it keeps no `.synprog`: what it stores is written in Conforma's own binary format.
That correction is the owner's and comes after the specification in `CLAUDE.md`, which
still names `.synprog`; the specification's other points (no text, 1/1000, incremental in
bounded memory) stand. On 2026-12-19 Conforma was at release 0.6.0 (the elliptic conformal
geometric algebra in full and the EC-HNSW index as the basis of meaning engines).

Where Conforma stood on 2026-12-18 (its own `HANDOVER.md` is the one to trust): seven
pull requests merged (the language with both back ends, structs and enums with type
parameters, modules, `match`, traits checked at the use, library modules, release builds
for Linux); functions kept in variables and fields and a WebAssembly target were being
built and were not on its `main`; traits checked once in the body were not started.
Unfinished work of that session, where it could be pushed, is on the branch
`ccr-775d47c4-dq9w4i` of `svr-net/conforma`.

Moving this engine onto Conforma is the last item of that list and is not started. When
it starts, the first step is a list of what the engine needs from the language (what it
stores, in Conforma's own binary format, read and written in bounded memory; actors on
fused kernels without locks; the geometric-algebra kernels; a parallel multidirectional
map and set) against what Conforma has; each gap becomes a language item
in `svr-net/conforma` before code is ported here.

## Two things with the name Conforma

- `svr-net/conforma`: the compiled language (checker, interpreter, ahead-of-time
  compiler, actor runtime). This is what the owner's direction above is about.
- In this repository, `src/conforma.cpp` and `docs/conforma.md`: a small language of
  conformal spaces that runs on a meaning program, written before the separate
  repository existed. It is on this repository's work branch only (see below).
  Replacing it with `svr-net/conforma` is not started.

## Where this repository stands

- `main` is release 3.9.0 (pull request 82). What each release brought and what was
  measured is in `README.md` and in `docs/3.0-store.md` to
  `docs/3.9-parallel-run-and-lists.md`. Do not restate a number from them without
  measuring it again on the store you are talking about.
- The work branch of the session that wrote this file (`ccr-775d47c4-dq9w4i`) holds
  commits that are not on `main` and have no pull request:
  - "Page: the link to what the program says names release 3.9's program"
  - "Conforma: a language of conformal spaces on the meaning program" (`src/conforma.cpp`,
    `docs/conforma.md`, tests in `tests/store_test.cpp` and `tests/driver.cpp`)
  - this file and the pointer to it in `CLAUDE.md`: **on `main` there is no
    `HANDOVER.md`**, so a session started from `main` does not see it

  Find them with `git log --oneline origin/main..origin/<that branch>`. Whether they go
  to `main` is the owner's decision; nothing here depends on them.

## The owner's constraints for this repository

`CLAUDE.md` has the instructions and the specification they add up to. The owner also
gave these, which hold for every change to the engine (the owner's words; `[...]` marks
a word left out):

- "NO COUNTING NO STATISTICS. NO [...] LLM CONCEPTS"
- "FORGET LLM [...] AND DO NOT USE ANY OF IT. IT IS FORBIDDEN!!!!!!!!"
- "Build it as QDisCoCirc generic circuits   of deterministic rules NO STATISTICS !!!!"
- "Do not mix grammar and meaning"
- "Meaning is not only one ordered direction it is multivectorised multidirectional
  multidimensional"
- "It is not necessary that spheres be exclusively conformally orthonormal as some parts
  of concepts can overlap from reasoning point of view."
- "We need everything to be balanced and happening in the same space to avoid
  misunderstanding of the systems"
- "Try to infer/imply the relationships from ecga rather then rules"
- "Rather then to do one directional ordered walk let's implement multidirectional
  parallel virtual actor walk (synaptic) which would not depend on order but rather
  references and relative geodesic distances."
- "Try not to use JSON as it is slow"

## How work is done here

- Build and test only through the `Dockerfile` and `docker build`. WebAssembly builds
  use `-fno-exceptions -fno-rtti`. No mutexes and no locks: spin-wait and
  compare-exchange only.
- Report only measured results; say "not verified" for anything else. Never claim
  something about the store without checking it. The owner has been given wrong claims
  before and does not accept them: check first, then say it.
- Do not ask the owner questions while doing the work; state the decision and its
  reason, and go on.
- Remove the local store before a commit (`rm -rf .meaning`). The session's stop hook
  expects everything committed and pushed.
- No personal names, e-mail addresses or model names in code, docs, commits or pull
  requests, apart from the attribution lines the session itself gives.
- On the cloud machine: Docker Hub pulls can answer 429, and `mirror.gcr.io` has worked
  as a mirror; if `docker info` fails, start `dockerd` and wait; a foreground command is
  cut off after 10 minutes, so long builds run in the background; only `gh api` (REST)
  works for GitHub.
