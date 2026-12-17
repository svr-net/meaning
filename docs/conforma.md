# Conforma: a language of conformal spaces, run on a meaning program

Conforma is a small language (`src/conforma.cpp`) that runs on a `.synprog` meaning program once the program has run. A source
declares spaces, names values in them, and asks for distances, nearest values, ways, region tests, layered dispatch and
conformal blocks. It reads what the engine already holds (the program's three conformal spaces, their spheres and points, and
the containments its certain gates placed) and stores nothing: the program format (13) and the store are unchanged, and the
release is still 3.9.0.

```
meaning-cli conforma SCRIPT|-                  # on the branch's program (--repo, --branch); exit 1 when a check or an expect fails
meaning-cli sketch conforma FILE SCRIPT        # on a program file, no store
meaning-cli sketch conforma --check SCRIPT     # the source alone: its form, types and spaces (no program read, names not looked up)
```
```js
const r = await store.conforma(src)            // meaning.js, the page's WebAssembly build: { ok, text }
```

Every answer is exact and the same whatever ran where: no random draw, no learned vector, no count of how often anything was
said. Where a search is cut short on purpose, the answer says so and says up to where it is complete.

## The idea, and what was built from it

The owner's design sketch describes "a spatial, similarity-native, and scale-aware language" whose runtime organizes "values,
types, dispatch, and queries across a conformal elliptic hierarchy". Its four core concepts, and what each became here:

| The sketch | Built | Where it departs, and why |
|---|---|---|
| "Conformal Spaces (space) as First-Class Types: A space defines curvature (kappa > 0), antipodal equivalence (elliptic vs. spherical), and a conformal scale field Omega(u) that warps local resolution across regions." | `space K = KIND elliptic`: a declared space is one of the engine's three (KIND, PLACE, NAME) with a curvature (hyperbolic, elliptic, flat). Values, sets, distances and ways carry their space as a type; two declared spaces never mix, and the checker says so before anything runs. `omega(x)` is the conformal factor at a value's scale. | Curvature is a choice of three, measured by the space's own largest scope R, not a free κ. All of an elliptic space lies within one hemisphere, so no two values are antipodes and identification has nothing to act on. Hyperbolic is the default: it is the engine's own measure (the walk's ln of a scope ratio). |
| "Geodesic & Conformal Proximity Instead of Exact Equality: Alongside exact equality (==), values support geodesic distance (~ or dist) and conformal distance (cdist), letting programs query "nearest", "within conformal radius", or "along a great-circle arc"." | `a ~ b` and `dist(a, b)`, `cdist(a, b)`, `nearest N to x`, `within R of x`, `within N hops of x`, `arc(a, b)`, beside `==` and `!=`. | A distance is read off scopes and containments only, never off where the layout put a sphere (release 3.5 measured that a distance of positions is layout, not meaning). `cdist` counts the containments crossed: it is the one distance no change of scale alters. |
| "Layered Dispatch & Hopping (hop / layer): Functions, rules, or associative stores can be indexed across hierarchical layers—coarse upper layers route quickly to the right semantic region, while fine lower layers resolve exact or local matches." | `layer(x)`, `layer(SPACE, N)`, `hop up x`, `hop down x n`, and `rule NAME on SPACE { in X => … }`: the arm of the nearest sphere, upward, that holds the value. The search itself goes layer by layer: up through the spheres that hold a value, down into what they hold. | Layers are not drawn at random as in HNSW: a value's layer is the longest chain of spheres it holds. `hops N` bounds the layers a search climbs and the answer says whether it is exact all the same, or below which distance it is complete. |
| "Angle-Preserving Transformations (conformal blocks): Blocks or morphisms that preserve local angular structure (similarity/orientation) while intentionally zooming in (expanding Omega) or zooming out (compressing Omega)." | `zoom x { … }` (also `conformal zoom x { … }`): the block sees only x's region, measured by x's own scope. `zoom out SPACE { … }` sees the space as the frame around saw it. On entry the frame's map (a translation and a dilation) is applied to every containment in it and the cosine of the angle the two spheres meet at must be the same number. | The map is checked on the engine's integer coordinates, exactly; it is not assumed. |

Not taken from the sketch, with the reason:

- **"trading strict determinism for scalable sub-linear routing"**, random layer draws, approximate answers that do not say
  so. The owner's standing rules for this engine are deterministic rules and no statistics. The one approximation offered
  is a bounded search, and it labels its own answer.
- **"often consuming embeddings/anchors produced by ML models"**. Forbidden here. A value is an entity the program names;
  its place is what the program's gates say of it.
- **Positions as meaning.** See the table: only scopes and containments enter a distance.
- **Antipodal identification** and a free κ. See the table.
- **"Location-transparent virtual actors with passivation & message passing"** as something a source declares. The engine's
  actors are parallel kernels (`src/actor.cpp`: claim-based launches, spin-wait and compare-exchange, no mutex): a rule over
  a set, a zoom's conformal tests and the index's ordering run on them, each value writing its own slot. A source does not
  declare actors, mailboxes or passivation. The standalone prototype in the `svr-net/conforma` repository follows the
  owner's second specification, which asks for those; it shares no code with this engine.
- **Writing.** A source reads a run program. It adds no gate and no sphere.

## A tour

The examples run on the program of these 33 sentences (`tests/store_test.cpp`, `conforma_text()`), and every line of output
below is one the store suite checks:

```
A beagle is a dog. A poodle is a dog. A dog is a mammal. A cat is a mammal. A whale is a mammal. A mammal is an animal.
A salmon is a fish. A trout is a fish. A fish is an animal. A sparrow is a bird. A bird is an animal.
An animal is an organism. A plant is an organism. A daisy is a plant. An oak is a tree. A tree is a plant.
A beagle is a pet. A cat is a pet. A goldfish is a pet. A goldfish is a fish.
A blue whale is a swimmer. A sperm whale is a swimmer. A hunting dog is a pet.
Paris is located in France. Lyon is located in France. France is located in Europe. Berlin is located in Germany. Germany is located in Europe.
Rex is a beagle. Tom is a cat. Marie Curie was born in Warsaw. Warsaw is located in Poland. Poland is located in Europe.
```

```
space K = KIND
space E = KIND elliptic
space F = KIND flat
show K
show K.dog, K.Rex
show K.beagle ~ K.poodle, dist(K.beagle, K.whale), cdist(K.beagle, K.whale), E.beagle ~ E.whale, F.beagle ~ F.whale
show arc(K.Rex, K.Tom)
show nearest 5 to K.beagle
show nearest 5 to K.beagle hops 1
show nearest 3 to K.beagle hops 1
```
```
K = KIND, hyperbolic: 23 spheres, 2 certain points, 25 containments, largest scope R = 162, scale factor 1/ρ, distances in nat
  layer 0: 13 spheres
  layer 1: 6 spheres
  layer 2: 2 spheres
  layer 3: 1 sphere
  layer 4: 1 sphere
K.dog = dog: a sphere of scope 6, layer 1 of K; lies in 1, holds 2
K.Rex = Rex: a point of K; lies in 1, holds 0
K.beagle ~ K.poodle = 2.197
dist(K.beagle, K.whale) = 4.394
cdist(K.beagle, K.whale) = 3
E.beagle ~ E.whale = 0.393249
F.beagle ~ F.whale = 0.197531
arc(K.Rex, K.Tom) = 2.197 over 4 hops, through pet
  up to beagle  0.000  Rex is_a beagle
  up to pet  1.099  beagle is_a pet
  down to cat  1.099  cat is_a pet
  down to Tom  0.000  Tom is_a cat
nearest 5 to K.beagle: 5 values
  Rex  0.000  1 hop
  dog  1.099  1 hop
  pet  1.099  1 hop
  cat  2.197  2 hops
  goldfish  2.197  2 hops
  (4 more as near as the last: among equals the order is by name)
nearest 5 to K.beagle hops 1: 5 values, bounded: complete below 2.197
  Rex  0.000  1 hop
  dog  1.099  1 hop
  pet  1.099  1 hop
  cat  2.197  2 hops
  goldfish  2.197  2 hops
  (3 more as near as the last: among equals the order is by name)
nearest 3 to K.beagle hops 1: 3 values, exact: the layers left out hold nothing nearer
  Rex  0.000  1 hop
  dog  1.099  1 hop
  pet  1.099  1 hop
```

Beagle and poodle meet in dog (scope 6, theirs 2): 2 ln 3 = 2.197. Beagle and whale meet in mammal (scope 18): 2 ln 9, three
containments apart. The same pair in the elliptic space: 4(atan(18/162) − atan(2/162)) = 0.393249 rad; in the flat one:
2(18 − 2)/162 = 0.197531 of R. One layer up from beagle the search has dog and pet and what they hold; mammal, one layer
beyond, is as near as the last value shown, so that answer is complete only below 2.197 and says it. The three nearest end
below what the bound left out, so that answer is exact, and says that.

```
rule family on K {
  in mammal => "mammal"
  in fish => "fish"
  in pet => "pet"
  else => "other"
}
show family(K.beagle), family(K.poodle), family(K.goldfish), family(K.oak), family(K.Rex)
show family(layer(K, 1))
show K.pet crosses K.dog, meet(K.pet, K.fish), K.fish apart K.dog
```
```
family(K.beagle) = pet
family(K.poodle) = mammal
family(K.goldfish) = fish
family(K.oak) = other
family(K.Rex) = pet
family(layer(K, 1)): 6 values
  bird  other
  dog  mammal
  fish  fish
  pet  pet
  swimmer  other
  tree  other
K.pet crosses K.dog = true
meet(K.pet, K.fish) = cross at goldfish
K.fish apart K.dog = true
```

A beagle lies in pet (one layer up) and in mammal (two): the nearer sphere's arm answers. A goldfish lies in fish and in
pet, equally near: the name decides. An oak lies in none of the three: `else`. Rex is a point at beagle: beagle's answer.

```
show E.beagle ~ E.poodle, omega(E.dog)
conformal zoom E.mammal {
  zoom E.dog {
    show E.beagle ~ E.poodle, omega(E.dog)
    zoom out E {
      show E.beagle ~ E.poodle, E.cat ~ E.dog
      zoom out E { show E.beagle ~ E.poodle, E.beagle ~ E.salmon }
    }
    show E.beagle ~ E.poodle
  }
}
```
```
E.beagle ~ E.poodle = 0.098700
omega(E.dog) = 0.012329
zoom E.mammal: 8 values, 3 hops deep, R 162 -> 18, 7 containments, 14 conformal tests, 0 failed
zoom E.dog: 4 values, 2 hops deep, R 18 -> 6, 3 containments, 6 conformal tests, 0 failed
E.beagle ~ E.poodle = 1.854590
omega(E.dog) = 0.166667
zoom out E: R 6 -> 18
E.beagle ~ E.poodle = 0.844373
E.cat ~ E.dog = 2.276777
zoom out E: R 18 -> 162
E.beagle ~ E.poodle = 0.098700
E.beagle ~ E.salmon = 1.237622
E.beagle ~ E.poodle = 1.854590
```

The same two values are 0.098700 rad apart in the whole space, 0.844373 in mammal's frame and 1.854590 in dog's: zooming in
stretches what the whole space held small. A zoom out sees the space as the frame around saw it, and values the inner frame
does not hold (cat, then salmon) can be named again.

## Spaces

`space NAME = KIND | PLACE | NAME [hyperbolic | elliptic | flat] [placed]`

- **KIND**: the engine's space of kinds. `is_a` puts a kind's sphere in the object's and an individual's point in it.
- **PLACE**: `located_in` and `capital_of` put an individual's sphere in the object's and a kind's point in it; `part_of`,
  `born_in`, `died_in`, `lives_in` and `found_in` put the subject's point in the object's sphere.
- **NAME**: the space of names. A kind's sphere lies in the sphere of the kind its name narrows (a blue whale in whale), by
  its name alone.

A declared space reads the containments of stored gates that are certain (not negated, not hedged) and that the geometry
placed as a sphere in a sphere or a point in a sphere; in NAME, the containments by name. `show K` prints what it holds, by
layer. Two declared spaces are two types, even two curvatures of the same engine space: a distance of one does not add to,
compare with or measure a value of another, and a rule decides only values of its own space.

A value is written `K.dog` or `K."blue whale"`: the entity of that name, where it has a sphere or a certain point in the
space. A name the program does not hold, or one with nothing in that space, is found by the checker.

## Scope and layer

A value's **layer** is the longest chain of spheres it holds, over every containment of the space. Its **scope** is
2·3^layer. That is the engine's own radius rule (a sphere that holds none has radius 2; one that holds spheres has thrice
the largest it holds) taken over every containment. A point has no scope: it lies at its sphere.

The engine's own radii follow the same rule over the spheres *first placed* in each sphere, and a sphere held by two things
lies in a lens whose radii the layout solver chose. `placed` reads those radii instead of the layers, and gives each
containment the length of its own stored gate in the walk, so the two can be compared (see Findings).

## Distance

A containment's length is F(scope that holds) − F(scope held), with F a function of scale:

| Curvature | F(ρ) | Conformal factor Ω(ρ) | Unit |
|---|---|---|---|
| hyperbolic | ln ρ | 1/ρ | nat |
| elliptic | 2·atan(ρ/R) | 2R/(R² + ρ²) | rad |
| flat | ρ/R | 1/R | parts of R |

R is the largest scope of the space (in a zoom's block: the frame's). All three are the same half-space over the engine's
coordinates with another conformal factor on its scale axis. The hyperbolic length is the walk's scope gap
(`sk::scope_gap`); the elliptic one is an integer CORDIC arctangent, so every build gives the same digits. Lengths are
integers in 2^-32 of the unit; hyperbolic distances print to three decimals (the walk's), the others to six.

- A point's containment has length 0, as in the walk.
- `dist(a, b)`, also written `a ~ b`: the least sum of lengths from a up to a sphere that holds both and down to b. It is
  twice F at the narrowest sphere that holds both, less F at a and at b. Where no sphere of the space holds both there is
  none (`none`), and `arc` says so.
- `cdist(a, b)`: the fewest containments on such a way.
- `arc(a, b)`: the way itself, each containment with its length and its gate.

**A point's containment stands only at an end of a way.** Where x's point lies, what x's own sphere holds does not lie:

```
Iron is found in hemoglobin. Hemoglobin is found in blood.
The Louvre is located in Paris. Paris is located in France. Mona Lisa is found in the Louvre.
```
```
P.iron in P.hemoglobin = true
P.hemoglobin in P.blood = true
P.iron in P.blood = false
P.iron ~ P.blood = none
P."Mona Lisa" in P.France = true
```

Iron's point lies in hemoglobin's sphere and hemoglobin's point in blood's sphere: the geometry holds no iron in blood, and
the walk derives none (`ask iron` gives `iron found_in hemoglobin` only). Mona Lisa's point lies in the Louvre's sphere,
which lies in Paris's and France's: it lies in each, and the walk derives `Mona Lisa found_in France`. The first version of
this file composed the two kinds of containment alike; reading answers on the 1 GiB program by hand found it (carbon and
hydrogen came out as near to `herb` as the `compound` that holds them), and a store test now holds the rule.

## The layered search

`nearest N to x [hops H]`, `within R of x`, `within N hops of x`.

The search climbs from x through the spheres that hold it and, from each, descends into what it holds; values come out
nearest first, by distance, then by hops, then by name. Every value as near as the N-th is weighed before the cut to N, so
an answer never depends on which was met first, and the values the cut left out as near as the last are counted in the
answer.

`hops H` lets the search climb H layers only. With it the search knows the least distance at which something beyond those
layers could first lie. Where the answer ends below that distance it is the full search's answer and prints `exact: the
layers left out hold nothing nearer`; otherwise it prints `bounded: complete below D`.

`hop up x [n]` and `hop down x [n]` are the layers themselves: what holds x (n layers up), what lies in it (n layers down).
`layer(SPACE, N)` is every sphere of one layer, by name.

## Regions

`a in b`, `a holds b`, `a crosses b` (something lies in both), `a apart b`, and `meet(a, b)`, which names which of the five
(`in`, `holds`, `cross at NAME`, `apart`, `same`). Each containment on the way that proves an `in`, a `holds` or a `crosses`
is confirmed on the placed spheres by the conformal inner product (`Geo::within`), and the run's last line counts those
tests and how many failed. A failed test fails the run.

## Rules: layered dispatch

```
rule NAME on SPACE {
  in X => expression
  in Y => expression
  else => expression
}
```

`NAME(value)` gives the arm of the nearest sphere, upward, that holds the value (the value itself counts): by distance,
then hops, then name. No arm and no `else` is a run-time error. In an arm, `it` is the value being decided. The arms give
one kind of answer: a string, a number, true or false, a value or a distance; an arm may call another rule.
`NAME(set)` decides each value of the set, each on an actor of its own (`actor::parallel_for`), and gives the list in the
set's order.

## Conformal blocks

`zoom VALUE [depth N] { … }`, `conformal zoom VALUE [depth N] { … }`, `zoom out SPACE { … }`.

A zoom's frame is the value and what lies in it (to N layers with `depth`). Inside the block:

- only the frame's values exist: naming another, or using a variable that holds one, stops the run with its line;
- the space is measured by the value's own scope, so an elliptic or a flat distance grows; a hyperbolic one does not, since
  1/ρ has no scale to grow by;
- other spaces are untouched.

On entry every containment in the frame is tested twice: as placed (`Geo::within`), and after the frame's map T(−c)·D(3),
where c is the value's centre: the conformal inner product of the two spheres must be exactly nine times what it was, so
κ, the cosine of the angle the two spheres meet at, is the same number, and the containment still holds. The header line
of the block reports the values, the depth, the change of R, the containments and the tests.

`zoom out SPACE` is allowed only where SPACE is zoomed in (the checker finds the others) and sees the space as the frame
around the innermost one saw it; nested, one frame further out each time.

## Checks before anything runs

A source is parsed and checked whole; if anything is wrong, every problem is reported with its line and nothing runs.
The checker finds: values, sets or distances of two declared spaces mixed in `~`, `dist`, `cdist`, `arc`, `meet`, `==`,
`in`, `+`, `<`, `within`; a rule applied to a value of another space; arms that give two kinds of answer; a name the
program does not hold or that has nothing in the space; `it` outside an arm; a name declared twice; a wrong kind of
argument; a `zoom out` with nothing to zoom out of; and errors of form. `--check` does the same on the source alone.

## Reference

```
space NAME = KIND|PLACE|NAME [hyperbolic|elliptic|flat] [placed]
let NAME = expression
show expression, expression, …
expect expression                      # true or false; a false one fails the run (it goes on and reports)
rule NAME on SPACE { in X => e … else => e }
zoom VALUE [depth N] { statements }    # also: conformal zoom …
zoom out SPACE { statements }
# a comment
```

Statements end at the line's end or at `;`.

| Expression | Gives |
|---|---|
| `K.name`, `K."a name"` | a value |
| `a ~ b`, `dist(a, b)` | a distance |
| `cdist(a, b)` | a whole number (−1: none) |
| `arc(a, b)` | a way |
| `nearest N to x [hops H]`, `within R of x`, `within N hops of x`, `hop up x [n]`, `hop down x [n]`, `layer(K, N)`, `top(S, N)` | a set |
| `a in b`, `a holds b`, `a crosses b`, `a apart b`, `==`, `!=`, `<`, `<=`, `>`, `>=`, `and`, `or`, `not` | true or false |
| `meet(a, b)` | a string |
| `layer(x)`, `scope(x)`, `count(S)` | a whole number |
| `omega(x)` | a number |
| `+`, `-` | numbers, or distances of one space |
| `NAME(x)`, `NAME(S)` | a rule's answer, or the list of its answers |

The last line of a run: `conforma: N shown, M expected, F failed; T conformal tests, X failed`. The run is `ok` (exit 0)
when nothing stopped it, every `expect` held and no conformal test failed.

## Measurements

Measured on the format-13 programs of 3.9.0, with `meaning-cli` built by the Dockerfile's `tools` target
(`docker build --target tools`) from this branch. The 1 GiB program is 1,071,463 bytes (from 1,077,396,850 bytes of
FineWeb-Edu text); the 200 MB program is 200,449 bytes. Counting appears here only because this section measures.

### The spaces

`show K, P, N` after `space K = KIND`, `space P = PLACE`, `space N = NAME`:

| Program | Space | Spheres | Certain points | Containments | Largest scope R | Spheres by layer, 0 first |
|---|---|---|---|---|---|---|
| 200 MB | KIND | 4,715 | 3,354 | 4,590 | 162 | 3,694 / 939 / 71 / 10 / 1 |
| 200 MB | PLACE | 1,364 | 1,427 | 1,568 | 54 | 1,247 / 112 / 4 / 1 |
| 200 MB | NAME | 8,090 | 0 | 6,284 | 18 | 6,149 / 1,835 / 106 |
| 1 GiB | KIND | 23,434 | 19,311 | 26,615 | 4374 | 18,309 / 4,431 / 484 / 145 / 45 / 12 / 4 / 4 |
| 1 GiB | PLACE | 6,468 | 7,120 | 7,949 | 54 | 5,843 / 587 / 36 / 2 |
| 1 GiB | NAME | 50,518 | 0 | 44,183 | 18 | 42,442 / 7,256 / 820 |

### Answers read by hand (1 GiB)

Sixty names taken at even steps through the sorted layer-0 lists (40 of KIND, 20 of PLACE), `nearest 5 to` each: 92 answers
(66 in KIND, 26 in PLACE). Four of the sixty names have no certain neighbour.

| | Answers | Right | Wrong | Cannot judge |
|---|---|---|---|---|
| KIND | 66 | 51 | 8 | 7 |
| PLACE | 26 | 20 | 2 | 4 |
| Both | 92 | 71 | 10 | 11 |

Every one of the ten wrong answers is a wrong or cut gate the reader wrote into the program, not an error of the search:
"Japanese is_a apt pupil", "Half of Keating's Triumph is_a bagpipe", "Internet is_a container", "Bigfoot lives_in India",
"Humayun died_in accidental", and kind names cut short ("cooperative investigative", "conductive", "multi", "purpose
computing machine", "word signifying"). For each of the 92 answers `arc` gives the same distance and the same number of
hops as the `nearest` list.

### Two thousand names (1 GiB)

2,000 names at even steps through the 18,309 layer-0 spheres of KIND, `nearest 10 to` each, in four spaces (scopes
hyperbolic, `placed`, elliptic, flat) and bounded to `hops 1` and `hops 2`: 12,000 searches.

- 4,372 answers in the hyperbolic space. 88 lists are empty, 1,401 hold one value, 197 are cut at ten; 511 hold more than
  one value.
- **Scopes against `placed`:** the same values in the same order in 1,875 of 2,000 lists, the same values in 1,913.
- **Hyperbolic against elliptic and against flat:** the same order in 1,929 lists, the same values in 1,944, for both.
  Elliptic and flat agree with each other in all 2,000. Of the 511 lists with more than one value, 71 change their order
  with the curvature.
- **The bounded search:** with `hops 1`, 1,903 lists are marked `exact` and all 1,903 are the full search's list; 97 are
  marked `bounded`, and 6 of them show the full search's values all the same. With `hops 2`: 1,988 marked `exact`, all
  the full search's list; 12 marked `bounded`, 1 of them showing the same values. The mark never claimed an exact answer
  that was not one (3,891 of 3,891); it is sometimes more careful than it needed to be (7 of 109).

### Rules and conformal blocks (1 GiB)

```
rule broad on K { in organization => "organization"; in animal => "animal"; in plant => "plant"; in disease => "disease";
                  in protein => "protein"; in "chemical substance" => "chemical substance"; in machine => "machine";
                  else => "other" }
show broad(layer(K, 0))
```

decides 18,309 values on the actor kernels: other 18,034, disease 70, plant 62, protein 50, chemical substance 33,
organization 28, animal 20, machine 12. Four conformal blocks in the same source:

```
zoom K."cooperative system": 115 values, 7 hops deep, R 4374 -> 4374, 114 containments, 228 conformal tests, 0 failed
zoom E.organization: 94 values, 6 hops deep, R 4374 -> 1458, 93 containments, 186 conformal tests, 0 failed
zoom E.plant: 109 values, 3 hops deep, R 4374 -> 18, 109 containments, 218 conformal tests, 0 failed
zoom P."South Asia": 37 values, 3 hops deep, R 54 -> 54, 36 containments, 72 conformal tests, 0 failed
```

The whole source ends `conforma: 14 shown, 0 expected, 0 failed; 709 conformal tests, 0 failed`. Its output is the same,
byte for byte, in four runs with the actor workers and in one run with `MEANING_WORKERS=0`.

### Time (1 GiB)

One machine, four cores, nothing else running; each command three times; the whole command each time, which loads the
program file, runs it and builds each declared space's index before the first answer.

| Source | Seconds (least / middle / most) | Peak memory |
|---|---|---|
| one space declared, nothing asked | 0.516 / 0.555 / 0.596 | 279 MB |
| 2,000 `nearest 10` searches in one space | 0.589 / 0.600 / 0.721 | 278 MB |
| 12,000 searches in four spaces | 0.748 / 0.769 / 0.826 | 280 MB |
| the rule over 18,309 values and the four blocks | 0.631 / 0.726 / 0.747 | 280 MB |
| the same with `MEANING_WORKERS=0` | 0.936 / 1.097 / 1.103 | 257 MB |
| the layer-0 lists of KIND and PLACE | 0.559 / 0.612 / 0.657 | 276 MB |

By the middle values, 2,000 searches add 0.045 s to loading and running the program, and the workers take the rule and
the blocks from 1.097 s to 0.726 s.

## Findings

1. **What is wrong in the answers is the reader's, not the search's.** Each of the ten wrong answers read by hand is a
   wrong or a cut gate; the distance and the hops of all 92 agree between `nearest` and `arc`.
2. **At 1/1000 most things have one certain neighbour.** 1,401 of 2,000 layer-0 kinds have exactly one, 88 have none. A
   `nearest` list longer than that is mostly the brothers of a thing under its kind.
3. **The top of the KIND hierarchy is four odd kinds.** Layer 7 is "acceptable battlefield", "amalgam", "artificial entity"
   and "cooperative system"; each holds `organization` (layer 6), which holds 93 values. They are over-broad or figurative
   `is_a` gates of the reader, and they are why the largest scope is 4374: `animal` is at layer 3, `plant` at 2, `city` at
   1. A scope-based distance to anything under `organization` is long for that reason alone.
4. **Curvature changes little here.** Elliptic and flat order every one of the 2,000 lists alike; they differ from
   hyperbolic in 71 lists, where they put the brothers under a narrow kind before a broad kind two layers up.
5. **`placed` shows the lens.** The engine places a thing that two things hold in a lens whose radii the solver chose, so
   a walk through it is longer than the scopes say: `nearest 5 to W."leishmaniasis"` puts malaria at 2.803 where the scopes
   give 2.197, after two brothers at 2.197. That is the 125 orders (of 2,000) that differ from the scopes. If distances
   read off the placed spheres are to mean something, the walk's stored distances should follow the scopes; this was not
   changed here, because it changes the engine's `ask` output.
6. **A point's containment must not be composed like a sphere's.** The first 1 GiB run gave `P.iron in P.blood` as true
   (iron is found in hemoglobin, hemoglobin's point lies in blood) while the walk derives no such fact. Now a point's
   containment stands only at an end of a way (the point rule above); a test holds both cases against the walk.
7. **The 1 GiB run found a wrong count that the small tests could not.** A block's conformal tests were tallied in slots
   indexed by chunk, on the belief that a chunk is never smaller than the grain; with 115 values it is (58), two chunks
   shared a slot, and a run with workers counted 110 containments where one without counted 114. Each value now has a slot
   of its own, and a test with a frame of 202 values holds the exact counts, with and without workers, over 50 runs.

## Tests

Added (none of the existing tests was changed):

- `tests/store_test.cpp`, eight tests named `store: conforma: …` and `store: meaning-cli conforma: …`:
  1. spaces, scopes, the three curvatures, points, `placed`, ways, the space of names, and the same text for the same
     sentences in another order;
  2. the layered search, its ties and the bounded mark;
  3. regions, rules over values and over sets, layers as sets, and the same error text in 30 runs when several values of a
     set have no arm;
  4. zooms, nested zooms, `conformal zoom`, `zoom out`, the frame error and a failing `expect`;
  5. the checker's messages, exact;
  6. a point's containment at the ends of a way, against what the walk derives;
  7. a frame of 202 values: exact counts of containments and conformal tests, the same text with and without workers, 50
     more runs;
  8. the CLI's three commands and their exit codes.
- `tests/driver.cpp`, in the page test: a source run in the page's WebAssembly build through `meaning.js` must give the
  native build's text, byte for byte, and a source that mixes two spaces must run nothing.

Run through the Dockerfile on this tree: `store-tests` 45 tests, 45 passed (the eight above among them); `native-tests`
250 of 250; the page test passed with the line "a source run in the page gives the native build's text (1665 bytes); two
spaces mixed: nothing runs"; the browser suites `run`, `run-st`, `bench` and `bench-st` passed (250 of 250 in each of the
first two, every native digest the same in the browser).

## Not verified

- Nothing was read by hand on the 200 MB program; only its spaces were measured.
- Of the 92 answers read by hand, 11 could not be judged. The 4,372 answers of the 2,000-name run were compared between
  spaces by program, not read.
- The NAME space was measured as a whole (its layers), not answer by answer. The `placed` spaces were compared with the
  scopes by order, not read by hand.
- In the browser (WebAssembly) build only one source of 1,665 bytes is compared with the native text, on a small program.
  No time and no large program were measured there.
- The times are from one machine, three runs each.
- Nothing here is in a release: the version stays 3.9.0, the page has no Conforma section, and `codemap.html` does not list
  `src/conforma.cpp`.
