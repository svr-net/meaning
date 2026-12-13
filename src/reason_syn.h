// Written by make from src/reason.syn: edit that file, not this one.
R"SYN(# The reasoner's decisions, written in .syn (docs/synaptic-language.md, step 8). Each kernel is a function of a few bits read
# off two records; compiled, it is the truth table qr::decide reads (src/reason.cpp) and the Reed–Muller circuit the QPU runs
# (src/qreason.cpp). Its input bits are its parameters' in order, its output bits its result's. The C++ *_rule functions in
# src/reason.cpp are the reference each kernel is checked against, on every input pattern (tests/qreason_test.cpp).
# Embedded in the build as src/reason_syn.h (make writes it from this file).

# ---- supersession and conflicts

enum Pair = nothing | override | conflict

# Two statements with the same wording skeleton: the newer overrides the older (an update), they conflict, or nothing.
# Bits that cannot change the outcome are left 0 and not read.
kernel pair(shared_entity, polarity_differs, figure_differs, both_assert, same_regime, same_slice, newer_updates, same_source: bool) -> Pair
  if not shared_entity or (not polarity_differs and not figure_differs) then return nothing   # nothing shared, or the same figure and sign
  if same_regime and (not same_slice or (both_assert and newer_updates)) then return if both_assert then override else nothing   # an update when both assert
  if same_source then return nothing   # within one source only an update counts
  conflict

enum ConfType = direct | scope_overlap | scope_conditional | modality
type Dim = {differs: bool, both_set: bool}   # a scope dimension: the values differ, both are set

# A conflict's type, and whether it is a contradiction rather than a context difference.
kernel classify(both_assert, same_regime: bool, region, environment, client, population, condition: Dim) -> (type: ConfType, unresolved: bool)
  if not both_assert then return (modality, false)            # one of them proposes, supposes or prescribes
  if not same_regime then return (scope_conditional, false)   # a context difference, whatever else they share
  let dims = [region, environment, client, population, condition]
  let disjoint = any d in dims: d.differs and d.both_set
  let partial = any d in dims: d.differs and not d.both_set
  (if disjoint then scope_conditional else if partial then scope_overlap else direct, not disjoint)

enum Status = open | resolved | context_difference | closed

# A conflict's status: in the current scan, or across commits (the lifecycle view).
kernel status(unresolved, settled, retired, lifecycle_view: bool) -> Status
  if not lifecycle_view then return if unresolved then open else if settled then resolved else context_difference
  if settled then return resolved
  if not unresolved then return context_difference
  if retired then closed else open

# ---- relations and their evolution

enum Judgment = nothing | retraction | clash

# A relation and its denial: a retraction (the denial says "no longer" and is the later), a clash, or nothing.
kernel edge(same_source, no_longer, denial_later, never_together: bool) -> Judgment
  if same_source or never_together then return nothing   # one record states what it states
  if no_longer then return if denial_later then retraction else nothing
  clash

# Two owners of one thing: a change of owner, and whether the second is the newer.
kernel owner(owners_differ, sources_differ, second_not_older: bool) -> (change: bool, second_newer: bool)
  if owners_differ and sources_differ then return (true, second_not_older)
  (false, false)

# A claim or relation across two commits: modified when any of its parts changed.
kernel delta(text, value, polarity, scope, confidence, modality, status: bool) -> bool
  text or value or polarity or scope or confidence or modality or status

# ---- rule bounds

# Whether a rule binds a statement: not itself, the same measured attribute when both name one, a shared entity when the rule
# names entities or either names no attribute, and scopes that meet.
kernel gate(same_statement, both_name_attribute, same_attribute, rule_names_entities, shares_entity, scopes_meet: bool) -> bool
  if same_statement or (both_name_attribute and not same_attribute) then return false
  if (rule_names_entities or not both_name_attribute) and not shares_entity then return false
  scopes_meet

enum Cmp = none | eq | lt | le | gt | ge | other else other   # a comparator; "other" is anything else (code 7 reads as it)
enum Order = equal | below | above else equal                 # the statement's figure against the rule's
type Interval = {lo: num = -inf, hi: num = inf, lo_open: bool = false, hi_open: bool = false}

# The comparator a denial means: "not over 300 ms" is <= 300 ms; none for "not exactly", which bounds nothing.
fn flip(c: Cmp) -> Cmp
  match c
    gt => le
    ge => lt
    lt => ge
    le => gt
    _ => none

fn interval(c: Cmp, v: num) -> Interval
  match c
    eq => Interval{lo: v, hi: v}
    le => Interval{hi: v}
    lt => Interval{hi: v, hi_open: true}
    ge => Interval{lo: v}
    gt => Interval{lo: v, lo_open: true}
    _ => Interval{}

fn below(a: num, a_open: bool, b: num, b_open: bool) -> bool   # a's end before b's start
  a < b or (a == b and (a_open or b_open))

fn disjoint(x, y: Interval) -> bool
  below(x.hi, x.hi_open, y.lo, y.lo_open) or below(y.hi, y.hi_open, x.lo, x.lo_open)

fn inside(x, y: Interval) -> bool   # x within y
  let lo_ok = x.lo > y.lo or (x.lo == y.lo and (not y.lo_open or x.lo_open))
  let hi_ok = x.hi < y.hi or (x.hi == y.hi and (not y.hi_open or x.hi_open))
  lo_ok and hi_ok

# A statement's figure against a rule's bound: both comparators bound something; the statement holds (its interval lies within
# the allowed one); a definite violation (the intervals are disjoint and both say what they measure); else a possible one.
# The kernel reads the order of the two figures, which is all the intervals depend on while both are finite.
kernel bound(rule_comparator: Cmp, rule_denial: bool, statement_comparator: Cmp, statement_denial: bool, order: Order, unstated: bool) -> (bounded: bool, holds: bool, definite: bool)
  let allowed = if rule_denial then flip(rule_comparator) else rule_comparator
  let got_cmp = if statement_denial then flip(statement_comparator) else statement_comparator
  if allowed == none or got_cmp == none then return (false, false, false)
  let ok = interval(allowed, 0)
  let got = interval(got_cmp, match order {below => -1, above => 1, equal => 0})
  if inside(got, ok) then return (true, true, false)
  (true, false, disjoint(got, ok) and not unstated)

# ---- counterfactuals

enum Finding = conflict | stale_dependency | rule_violation | cycle | loop   # codes 5 to 7: outside the domain

# A finding of main or of a branch, judged in one space: the branch introduces it or resolves it. The merge gate is closed while
# anything is introduced.
kernel cf(kind: Finding, in_main, blocks_in_main, in_branch, blocks_in_branch, grown: bool) -> (introduced: bool, resolved: bool)
  match kind
    conflict | rule_violation => (in_branch and blocks_in_branch and not in_main, in_main and blocks_in_main and not blocks_in_branch)   # only what blocks counts
    stale_dependency | loop => (in_branch and not in_main, in_main and not in_branch)
    cycle => (in_branch and not in_main, in_main and not in_branch and not grown)   # gone, not grown into a larger cycle

# ---- the passes, as rules (steps 9 to 11)
# What the reasoner walks, written as relations over the knowledge the engine gives (input rel: relation, statement, names). An
# edge and a statement are named by their place in the knowledge. The engine reads judged, walkable, supersession, stale_from,
# stale_dependency and cycle (src/reason.cpp: judged, walkable, supersessions, stale_deps, dep_cycles); the C++ passes there
# are the reference every relation here is checked against (tests/synlang_test.cpp), and run instead under qr::native. A
# program with use reason may replace any of these declarations for its own checks (override; docs/synaptic-language.md).

input rel relation
input rel statement
input rel names

# A current denial and a current positive relation of the same subject, predicate and object, judged by the edge kernel: the
# denial retracts it (a later "no longer" from another source), clashes with it, or neither.
rel judged(positive: int, negative: int, judgment: Judgment)
derive judged(p, n, edge(ps == ns, g == "no_longer", if nt != pt then nt > pt else nq > pq, false)) when
    relation(edge: n, subj: s, pred: r, obj: o, negation: g, source: ns, time: nt, seq: nq, current: true), g != ""
    relation(edge: p, subj: s, pred: r, obj: o, negation: "", source: ps, time: pt, seq: pq, current: true)
rel retracted(edge: int)
derive retracted(p) when judged(p, _, retraction)
rel clashes(positive: int, negative: int)
derive clashes(p, n) when judged(p, n, clash)

# What reasoning walks: a current positive relation that no denial retracts.
rel walkable(edge: int)
derive walkable(e) when relation(edge: e, negation: "", current: true), not retracted(e)

# Supersession: a walkable supersedes makes its object stale, and so does a current deprecated statement whatever it names
# (stale_from: how, 0 a supersession and 1 a statement, and its place, which orders the stale entities as the engine lists them).
rel supersession(edge: int)
derive supersession(s) when relation(edge: s, pred: "supersedes"), walkable(s)
rel stale_from(entity: str, how: int, place: int)
derive stale_from(e, 0, s) when supersession(s), relation(edge: s, obj: e)
derive stale_from(e, 1, f) when statement(fact: f, status: "deprecated", current: true), names(f, e)
rel stale(entity: str)
derive stale(e) when stale_from(e, _, _)

# A walkable dependency on a stale entity.
rel stale_dependency(edge: int)
derive stale_dependency(d) when relation(edge: d, pred: "depends_on", obj: e), walkable(d), stale(e)

# Dependency cycles: the strongly connected parts of the walkable depends_on edges with two members or more, or one that
# depends on itself, each member with the part's least member (components: Tarjan's algorithm, linear in the edges; a rule
# that pairs every member with every one it reaches would hold a pair per member and member reached).
rel depends(a: str, b: str)
derive depends(a, b) when relation(edge: e, subj: a, pred: "depends_on", obj: b), walkable(e)
rel cycle(member: str, component: str) = components(depends)
)SYN"
