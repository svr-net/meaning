# What was measured of earlier releases

The current release's numbers are in the [README](../README.md#measured), and each release from 4.7.0 on carries its quality
report. These are kept as they were written with each release: the texts, sizes and sets differ from one to the next.

## Time, memory and size

Release 12.0.0, measured on 30 December 2026 in turn with 11.0.0, on one machine with 4 processors and nothing else running. In short: a large
text takes a third less room in the store, and a question to it about half the time; reading takes from 3% to 33% less.

**A large store.** The same 700,079,331 bytes of FineWeb-Edu, read in 35 sections:

| | 11.0.0 | 12.0.0 |
|---|---:|---:|
| Bytes of the store | 222,778,585 | 145,999,485 |
| Of the text | 1/3.1 | 1/4.8 |
| Of it the facts | 196,382,952, with their names and wordings | 94,231,330 |
| the names and wordings, and what finds them | 24,153,909 | 49,526,414 |
| Nine questions to `serve`, one after another | 307 s | 148 s |
| Each of them | 8 to 57 s | 6 to 32 s |
| Peak memory of `serve` | 2,476 MiB | 2,504 MiB |

The answers name the same facts; two or three of their counts differ by 1 or 2, as 11.0.0 did not find a name that another section writes with
other capitals. A question to a store of this size is still slow, as it has to gather up to 524,288 facts.

**1 GB.** Another 300,337,452 bytes were read into that store by the last build before the version was set to 12.0.0, which writes the same file
of the 2.0 MB text as 12.0.0, to the byte. The rest was measured with 12.0.0. `verify` finds all of it in order:

| | 12.0.0 |
|---|---:|
| Text | 1,000,416,783 bytes |
| Bytes of the store | 206,635,877, 1/4.8 of the text |
| Of it 50 sections | 134,630,907 |
| their 5 indexes | 69,598,930 |
| the words | 2,241,283 |
| the branch's own file | 164,757 |
| Facts; names, counted in each section | 25,802,447; 11,105,979 |
| Peak memory of reading the 300 MB | 1,375 MiB |
| The same nine questions to `serve` | 236 s, each 9 to 69 s |
| Peak memory of `serve` | 3,272 MiB |

So the store grows as the text does, and so does the time of a question. The time of reading is not given: it was read with pauses and beside
other work. The first 700 MB were not read to the end of their file, so their facts say where in it they stand, but not its SHA-1, which is
known only at the end. After `ingest`, 5,552,575 bytes more lay there, of indexes that a later one had replaced, until `tidy` removed them.

**Reading**, `ingest --rows` of FineWeb-Edu:

| Text | 11.0.0 | 12.0.0 | Peak memory, 11.0.0 | 12.0.0 | Bytes of the files, 11.0.0 | 12.0.0 | Facts |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes | 13.5 and 11.4 s | 13.1 and 10.7 s | 429 and 430 MiB | 406 and 392 MiB | 620,491 | 620,622 | 53,525 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 30.2 s | 20.3 s | 603 MiB | 464 MiB | 848,678 | 848,411 | 79,006 |
| 10,700,241 bytes | 60.7 and 63.0 s | 52.6 and 52.9 s | 763 and 769 MiB | 552 and 554 MiB | 3,083,142 | 3,083,320 | 283,632 |
| 62,337,678 bytes: 3 sections and the branch's own file | 409.9 s, before | 384.7 s | 1,038 MiB | 818 MiB | 17,752,218 | 14,583,359 | 1,627,525 |

A sentence of more than 126 tokens is cut in two now (it was 252), so the facts of such sentences differ: of the 53,515 facts of the first
text 39 are gone and 49 are new, all of six sentences; the long documents give 531 fewer than the 79,537 before, some 0.7%.
A branch in one file is written as before, so only a branch with sections is smaller.

**One question, one command**, to the 62.3 MB, two runs each; `serve` answers the same in 0.1 to 2.1 s (11.0.0: 0.2 to 2.2 s) and holds at most 637 MiB (680):

| Question | 11.0.0 | 12.0.0 | Peak memory, 11.0.0 | 12.0.0 |
|---|---:|---:|---:|---:|
| `ask photosynthesis` | 0.9 to 1.0 s | 0.4 s | 343 MiB | 219 MiB |
| `ask water` | 1.4 to 1.6 s | 0.9 s | 351 MiB | 239 MiB |
| `impact water` | 1.4 to 1.5 s | 1.0 s | 375 MiB | 267 MiB |
| `path water cancer` | 0.9 s | 0.5 to 0.6 s | 333 MiB | 237 MiB |
| `like photosynthesis` | 1.0 to 1.2 s | 0.6 s | 376 MiB | 239 MiB |
| `like water` | 2.6 to 2.9 s | 2.2 s | 472 MiB | 385 MiB |

**Many questions**, `meaning serve` with the 10.7 MB text, 1,199 of them, asked 25 s after it began. The names were drawn at random:

| Question | The same answer | Middle, 11.0.0 | 12.0.0 | Longest, 11.0.0 | 12.0.0 |
|---|---:|---:|---:|---:|---:|
| `ask` | 200 of 200 | 1.2 ms | 1.3 ms | 27 ms | 17 ms |
| `impact` | 200 of 200 | 1.2 ms | 1.3 ms | 17 ms | 14 ms |
| `find x ? ?` | 200 of 200 | 0.6 ms | 0.6 ms | 77 ms | 71 ms |
| `find ? ? x` | 200 of 200 | 0.6 ms | 0.6 ms | 78 ms | 72 ms |
| `path` | 199 of 199 | 1.0 ms | 1.1 ms | 3 ms | 3 ms |
| `like` | 200 of 200 | 8.7 ms | 8.8 ms | 173 ms | 150 ms |

- **Speed:** 151 to 204 KB/s on the 4 processors; 162 KB/s over the 62.3 MB. At that rate 50 GB would take 3.6 days on such a machine, and
  50 TB ten years: a text of that size is read in parts by many machines, and their branches joined by `merge`, which takes over the
  sections as they are. Not run beyond 1 GB: not verified.
- **Sizes:** the executable is 5,630,712 bytes; the grammar, 3,447,970, and the words, 2,241,283, are kept once for all texts.
- **The page** was measured with 11.0.0 (below) and not again.
- **Long headings:** a table of contents of 231 words, nearly all capitalized, is one sentence no linkage links whole:
  reading it alone takes 8 s and 605 MiB (measured with 6.2.0).

Release 11.0.0, measured on 30 December 2026 in turn with 10.7.0, on one machine with 4 processors and nothing else running. The same
measurement an hour before gave times up to 15% off these. In short: the facts read are the same; reading takes from 5% less to 16% more time;
a command that answers one question takes 0.1 to 0.3 s more; memory grows by up to 140 MiB. That is what it costs that all of the language is
now asked of the index, and none of it stands in the code or in tables made beforehand.

**The index.** Everything in the files is looked up again by its name (`meaning index`), and all of it is found: 111,357 entries with the
page's example text, 611,419 with a 10.7 MB text, 2,902,779 with a 62.3 MB text in sections. 10.7.0 finds 20 of the language's 111,268.

**Reading**, `ingest --rows` of FineWeb-Edu:

| Text | 10.7.0 | 11.0.0 | Peak memory, 10.7.0 | 11.0.0 | Bytes of the files | Facts |
|---|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes | 9.9 and 9.7 s | 10.6 and 10.4 s | 367 and 432 MiB | 430 and 429 MiB | 620,491 | 53,515, the same |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 24.4 s | 23.1 s | 574 MiB | 656 MiB | 848,678 | 79,537, the same |
| 10,700,241 bytes | 55.6 s | 64.4 s | 704 MiB | 719 MiB | 3,083,142 | 283,622, the same |
| 62,337,678 bytes: 3 sections and the branch's own file | 392.7 s | 409.9 s | 899 MiB | 1,038 MiB | 17,752,218 | 1,627,840, the same |

**One question, one command**, to the 10.7 MB text (131,309 names), two runs each:

| Question | 10.7.0 | 11.0.0 |
|---|---:|---:|
| `ask`, `find`, `path`, `impact` | 0.7 to 1.0 s | 0.8 to 1.2 s |
| `findings` | 0.9 and 1.1 s | 1.1 and 1.1 s |
| `like` | 4.7 to 5.4 s | 5.2 to 5.6 s |
| `space`, of everything | 4.9 and 4.9 s | 6.2 and 6.3 s |

**Many questions**, `meaning serve` with the 10.7 MB text, 1,199 of them, asked 25 s after it began. The names were drawn at random:

| Question | The same answer | Middle, 10.7.0 | 11.0.0 | Longest, 10.7.0 | 11.0.0 |
|---|---:|---:|---:|---:|---:|
| `ask` | 200 of 200 | 1.1 ms | 1.2 ms | 6 ms | 16 ms |
| `impact` | 200 of 200 | 0.8 ms | 1.2 ms | 8 ms | 16 ms |
| `find x ? ?` | 200 of 200 | 0.5 ms | 0.6 ms | 77 ms | 70 ms |
| `find ? ? x` | 199 of 200 | 0.5 ms | 0.6 ms | 97 ms | 76 ms |
| `path` | 199 of 199 | 0.9 ms | 1.1 ms | 3 ms | 4 ms |
| `like` | 186 of 200 | 7.5 ms | 8.9 ms | 134 ms | 160 ms |

- **Answers that differ:** in 14 of the 200 `like` other names are shown of those that are equally near, as some names lie elsewhere in
  their sphere; one `find` lists six facts more, which 10.7.0 left out against its own rule. A fact that joins a name to itself, as "a cook book pays for
  a cook book", is told by `ask` and `find`; 10.7.0 has it in its file and no question reaches it. The 62.3 MB have 11 such facts.
- **Just after the start:** the first answer takes 5.1 to 6.2 s in both, as it waits for the text to be in the space. While the links between near
  neighbours are being made a question waits some 20 ms more. `serve` holds at most 375 to 404 MiB (10.7.0: 449 to 474).
- **In sections:** to the 62.3 MB a question takes 0.2 to 2.1 s (10.7.0: 0.2 to 2.2 s) and `serve` holds at most 686 MiB (553); all answers but one
  line of a `like` are the same.
- **The page**, in Chromium with the 10.7 MB text: it is ready in 0.8 to 0.9 s (0.6), the first text added takes 0.35 s (0.2) and those after it
  0.1 s (0.1); asked at once after loading, `like` takes 1.2 to 1.6 s (1.2 to 1.3) and `ask` 0.5 s (0.35); 1 s after it `ask` takes 0.05 s (0.05).
  It reads 1,000,000 bytes in 8.3 s under Node.js (8.0 and 8.2). All it downloads is 3.49 MB (3.47).
- **Sizes:** the executable is 5,425,880 bytes; the grammar, 3,447,970, and the words, 2,241,283, are kept once for all texts.

- **Speed:** 133 to 194 KB/s on the 4 processors, the long documents the slowest; 152 KB/s over the 62.3 MB. At that rate 50 GB would take 3.8
  days on such a machine, and 50 TB ten years: a text of that size is read in parts by many machines, and their branches joined by `merge`,
  which takes over the sections as they are. Not run beyond 62.3 MB: not verified.

Releases 10.0.0 to 10.7.0:

10.7.0 reads as 10.0.0 does and writes the same file. What was new in 10.2.0 is measured below, in turn with 10.0.0, and after it what was
new in 10.3.0 and 10.4.0, the first `like` on the page, in 10.5.0, the first `ask`, in 10.6.0, every question after it, and last how 10.7.0 compares. The table of texts is 10.0.0's.

Release 10.0.0, the native executable, 4 processors, `ingest --rows`, with nothing else running; the times and memory of 9.0.0 were measured
earlier on the same day (two runs each of the first text, one of the others):

| Text | Read and written | 9.0.0 | Peak memory | 9.0.0 | Bytes of the files | Of the text | Facts kept | Names |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 10.8 and 10.9 s | 12.0 and 16.0 s | 392 and 414 MiB | 378 and 405 MiB | 620,492 | 1/3.3 | 53,515 | 30,848 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 29.4 s | 26.7 s | 575 MiB | 532 MiB | 848,678 | 1/3.6 | 79,537 | 40,722 |
| 10,700,241 bytes of FineWeb-Edu | 63.4 s | 68.0 s | 726 MiB | 748 MiB | 3,083,142 | 1/3.5 | 283,622 | 131,309 |
| 62,337,678 bytes of FineWeb-Edu: 3 sections and the branch's own file | 391.8 s | not run | 988 MiB | not run | 17,752,221 | 1/3.5 | 1,627,840 | 712,758, counted in each file |

The facts are those of 9.0.0. A few that a text says twice are now placed where it says them first; 9.0.0 placed them at the second.

**Memory does not grow with the text.** It holds the part that is not yet a section, and what the readers of the four threads work with.
With sections of 40,000 facts the same 62.3 MB kept 240 to 394 MiB in use in each of six minutes, by the average of the minute, as much in the fifth as in
the first; the process had some 500 MiB and at most 862. With sections of the usual size it has up to a section's 524,288 facts more.

| | 10.2.0 | 10.0.0 |
|---|---:|---:|
| The executable, without the grammar | 5,214,352 bytes | 5,054,640 bytes |
| The page's engine (WebAssembly), compressed | 1,598,215 bytes | 1,562,186 bytes |
| The grammar | 1,257,124 bytes | the same |
| Its words | 539,043 bytes | the same |

A store keeps the grammar and its words once, 1.8 MB together, however many texts and branches it holds.

**A branch in one file.** `meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes:

| Question to `serve` | 10.2.0 | 10.0.0 |
|---|---:|---:|
| the program read and put in the space, in 10.2.0 with the links between near names, before the first answer | 3.4 to 3.5 s | 2.6 to 2.7 s |
| `ask dog`, `ask bacterium`, `ask city`, `ask leadership` | 1 to 16 ms | 1 to 17 ms |
| `path dog animal`, `path cat animal` | 0.3 to 0.7 ms | 0.3 to 0.6 ms |
| `impact water`, `impact bacterium`, `impact smoking` | 0.1 to 0.8 ms | 0.1 to 0.8 ms |
| `find ? cause cancer`, `find bacterium cause ?`, `find ? is toxic`, `find ? produces oil` | 0.4 to 7 ms | 0.4 to 5 ms |
| `like dog`, `like bacterium`, `like city`, `like leadership` | 9 to 54 ms | |
| `findings`, and `findings` again | 211 to 228 ms, then under 1 ms | 206 to 216 ms, then under 1 ms |
| Peak memory | 419 to 485 MiB | 354 to 367 MiB |

So the links cost 0.8 s when a program of this size is loaded, and some 100 MiB.

A question in a process of its own (`ask water`, `ask dog`, `path dog animal`, `find ? is toxic`, `findings`) puts in only its part and takes
0.8 to 0.9 s and 146 to 160 MiB on that program (the median of 3 each; 10.0.0 0.8 to 1.0 s and 145 to 158 MiB). `like dog` looks for the
nearest among all names, so it puts in the whole program: 3.3 s and 467 MiB.
So holding the program pays from about the fifth question on.

**A branch in sections.** On the 62.3 MB, three runs of twelve questions one after another to `serve`, and of single questions each in a process of
its own:

| Question | To `serve` | In a process of its own | Its peak memory |
|---|---:|---:|---:|
| `ask water`, the first question asked | 1.2 to 1.3 s | 1.2 s | 318 to 319 MiB |
| `ask water` again | 0.5 to 0.6 s | | |
| `ask photosynthesis` | 0.11 to 0.14 s | 0.8 to 0.9 s | 286 to 317 MiB |
| `impact water` | 0.6 s | 1.3 to 1.4 s | 341 to 349 MiB |
| `find ? causes cancer` | 0.3 to 0.4 s | 1.0 to 1.3 s | 321 to 334 MiB |
| `path water cancer` | 0.14 to 0.15 s | 0.8 to 1.0 s | 294 to 309 MiB |
| `ask person`, the slowest of the others | 1.0 s | | |
| `like photosynthesis` (10.2.0) | | 0.8 s | 312 MiB |
| `like water` (10.2.0) | | 2.2 s | 427 MiB |

After the twelve `serve` held 349 to 362 MiB. The three sections are not enough for an index, so each question asks them all. The same text cut into 40
sections of 40,000 facts, 32 of them listed by two indexes, takes 1/3.2 of the text, as a name is held once in each section that says something
of it; the same questions took 0.05 to 1.3 s and at most 282 MiB. How long a question takes on thousands of sections: not verified.

In the page's engine (WebAssembly, one thread, under Node.js, two runs) the first question to the 10.7 MB program takes 5.5 s, at 386 and
392 MiB, and the next ones 3 to 19 ms, the first `findings` 0.2 s. With 10.2.0 it took 5.0 and 5.4 s, at 390 and 395 MiB, and
the first `like` 12 s, as it had the links between near names made. With 10.3.0 the first question took 4.3 s, at 404 and 410 MiB, and the first `like` right
after it 52 and 55 ms, comparing the name with every entry; all links were made 4.9 and 5.0 s after the first question, in steps of at most 30 ms, and `like`
took 11 and 12 ms along them, at 472 and 475 MiB. For 36 names, `like` answered the same to the byte before and after. On the page in Chromium, the program put in as a file,
the first `like` as the first question took 48 and 64 ms when asked 5 s later (a third run, 6 s later, 35 ms), and 4.4 s when asked at once, as the program is put in the space first;
with 10.2.0, asked at once, 14.9 s.

10.4.0 puts the names in first. On the page in Chromium, with the program of the 10.7 MB text put in as a file, a new page for each time:

| The first `like` asked | 10.4.0 | 10.3.0 |
|---|---:|---:|
| at once after loading | 1.13 and 1.16 s | 4.66 s |
| 0.5 s, 1 s and 1.5 s after it | 0.72, 0.32 and 0.17 s | 3.05 s after 1.5 s |
| 2.5 s and 4 s after it | 84 and 88 ms | |

It waits for no more than the piece in hand, 0.15 s at most once the names are in. For 200 names `like` answered the same right after loading as
later. Any other question waited for all of the program: `ask` after two `like` at once took 3.3 and 3.4 s more, which is as long in all as
with 10.3.0. The file is read once, where 10.3.0 read it again for the first question and for `info`.

10.5.0 puts what a question needs in before its turn. The same page and program, a new page for each time:

| The first question asked | 10.5.0 | 10.4.0 |
|---|---:|---:|
| `ask`, at once after loading | 0.37, 0.40 and 0.41 s | 5.7 s |
| 0.2 s and 0.5 s after it | 0.25 and 0.15 s | |
| 1 s after it | 64 and 66 ms | 5.7 s |
| 2 s after it | 0.11 s | |
| `like`, at once after loading | 1.22 s | 1.13 and 1.16 s |
| 1.5 s and 2.5 s after it | 0.38 and 0.12 s | 0.17 s and 84 ms |

What is left at once after loading is reading what the 69,531 kinds of link and the names say, which every question but `like` needs. It is done
first now, each word looked up once, so the names are in a little later and `like` with them. Of 570 questions of five kinds (`ask`, `like`,
`find`, `path`, `impact`) none was answered otherwise before all of the program was in than after. Along the links between near names, once those are
made, 18 of the 200 `like` among them were answered a little otherwise than by comparing every name, as such a search is approximate; with 10.4.0
12 of 200.

10.6.0 asks the space what lies in what, along edges, and no longer copies the program for every question, which 10.5.0 and 10.5.1 did. In the
page's engine (WebAssembly, one thread, under Node.js), with all of the same program in the space, both releases in one process and each
question asked of both in turn, the middle time and the longest, in two runs:

| Question | 10.6.0 | 10.5.1 |
|---|---:|---:|
| `ask`, 107 names | 4.3 and 4.5 ms, at most 61 ms | 26 and 27 ms, at most 70 ms |
| `find`, 121 of them | 13 and 16 ms, at most 93 ms | 29 and 34 ms, at most 113 ms |
| `path`, 53 of them | 1.5 and 1.6 ms, at most 3 ms | 24 and 25 ms, at most 29 ms |
| `findings`, the first time | 0.29 and 0.44 s | 0.25 and 0.37 s |
| The drawing of the whole branch, 60 spheres | 0.67 s | 0.47 s |
| All of it in the space, three runs each | 4.7, 5.5 and 6.5 s | 4.7, 5.3 and 5.8 s |
| The space | 226,653 entries, 401,294 edges | 226,643 entries, 322,128 edges |

`impact`, asked of 100 names in a run of its own, takes 0.7 ms, at most 13 ms. The 79,166 edges more are those of names that
say what they are ("smoke detector", a detector). Of 682 questions asked for all they have to tell, `ask` and `find` gave the same lines, but
for 6 answers that name another way as short, and `impact` the same names after as many steps. Of names told alike `ask` gives what a text
says before what a name says by itself, and each of the two by name, so a list cut short may show others.

On the page in Chromium, three times each, the first `ask` takes 0.34, 0.35 and 0.45 s at once after loading (10.5.1: 0.36, 0.46 and 0.56 s)
and 42 to 57 ms when asked 1 s after it (69 to 94 ms); the first `like` at once 1.2, 1.2 and 1.8 s (1.2, 1.3 and 1.3 s).

10.7.0 is built with Conforma 5.0.0, whose spaces have nineteen calls in place of more than eighty, and does what 10.6.0 does: of 463,123
bytes of FineWeb-Edu both write the same file to the byte. In the page's engine under Node.js, the same program of the 10.7 MB, both in one
process and each question asked of both in turn, 299 of 300 answers are the same; the other is a `like`, whose search is approximate.

| Question, of 50 names each | 10.7.0 | 10.6.0 |
|---|---:|---:|
| `ask` | 3.1 ms, at most 17 ms | 3.4 ms, at most 16 ms |
| `find`, what causes it | 3.7 ms, at most 23 ms | 4.1 ms, at most 24 ms |
| `find`, all it does | 8.9 ms, at most 33 ms | 9.2 ms, at most 34 ms |
| `path` | 1.3 ms, at most 3 ms | 1.2 ms, at most 3 ms |
| `impact` | 0.8 ms, at most 5 ms | 0.8 ms, at most 3 ms |
| `like` | 26 ms, at most 132 ms | 27 ms, at most 128 ms |
| `findings` asked after the first question, so that all goes in, three runs | 4.6, 5.1 and 5.3 s | 4.4, 4.5 and 5.3 s |

The command that answers one `like`, three runs each in turn, took 5.2 to 5.3 s (10.6.0: 4.8 to 5.1 s), a part of it as the kinds of link take
0.1 s longer to go in; the others took as long as before.

In a browser (Chromium, 4 processors, the page and its engine in workers), 10.1.0 and 10.0.0 in turn, two runs each:

| In the page | 10.1.0 | 10.0.0 |
|---|---:|---:|
| 1,000,000 bytes of the long documents read, with 3 workers | 8.8 s | 8.7 and 8.9 s |
| the longest the page stood still meanwhile | 9 and 13 ms | 11 and 15 ms |
| after a reload, the first question to them | 0.5 s | 0.9 s |
| after a reload, the first question to the program of the 10.7 MB | 5.8 and 6.0 s | 6.2 and 6.4 s |
| after a reload, `ask photosynthesis` of the 62.3 MB in sections | 2.1 and 2.2 s | 2.0 and 2.1 s |
| the engine, compressed (meaning-core.wasm, meaning-core.js) | 1,560,680 and 29,861 bytes | 1,562,186 and 25,791 bytes |
| `meaning.js` | 162 lines | 278 lines |


Release 9.0.0, the native executable, 4 processors, `ingest --rows`, with nothing else running, and 8.5.0 in turn with it (two runs each of the
first text, one of the others):

| Text | Read and written | 8.5.0 | Peak memory | 8.5.0 | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 12.0 and 16.0 s | 20.2 and 20.5 s | 378 and 405 MiB | 644 MiB | 620,492 | 1/3.3 | 53,515 | 30,848 | 0 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 26.7 s | 40.7 s | 532 MiB | 755 MiB | 848,677 | 1/3.6 | 79,537 | 40,722 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 68.0 s | 102.2 s | 748 MiB | 770 MiB | 3,083,142 | 1/3.5 | 283,622 | 131,309 | 0 |

It keeps 7 to 11% more facts of the same texts than 8.5.0 (49,687, 71,748 and 265,230), so its files are 7 to 9% larger.

| | 9.0.0 | 8.5.0 |
|---|---:|---:|
| The executable, without the grammar | 4,649,008 bytes | 4,579,344 bytes |
| Its start (`meaning version`, the median of 20, three times) | 3.0 to 4.3 ms | 3.0 to 3.4 ms |
| The page's engine (WebAssembly), compressed | 1,402,378 bytes | 1,358,067 bytes |
| The grammar | 1,257,124 bytes | 3,449,245 bytes |
| Its words | 539,043 bytes | in the grammar |

A store keeps the grammar and its words once, 1.8 MB together, however many texts and branches it holds.

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, each release on the program it
wrote:

| Question to `serve` | 9.0.0 | 8.5.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 3.2 s | 3.4 to 3.7 s |
| `ask dog`, `ask bacterium`, `ask city`, `ask leadership` | 2 to 16 ms | 1 to 17 ms |
| `path dog animal`, `path cat animal` | 0.5 to 0.7 ms | 0.5 to 0.6 ms |
| `impact water`, `impact bacterium`, `impact smoking` | 0.3 to 0.9 ms | 0.4 to 1.8 ms |
| `find ? cause cancer`, `find bacterium cause ?`, `find ? is toxic`, `find ? produces oil` | 0.5 to 6 ms | 0.3 to 6 ms |
| `findings`, and `findings` again | 201 to 208 ms, then under 1 ms | 438 to 532 ms, then under 1 ms |
| Peak memory | 348 to 369 MiB | 292 to 300 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.8 to 1.0 s and 140 to 154 MiB on that program (the median of 3 each;
8.5.0 0.6 to 0.9 s and 119 to 129 MiB: 9.0.0 loads the words file first, as the engine holds no word forms). So holding the program pays
from about the fifth question on.

In the page's engine (WebAssembly, one thread, under Node.js, two runs) the first question to the 10.7 MB program takes 5.9 s, at 368 and
390 MiB, and the next ones 3 to 24 ms, the first `findings` 0.3 s. A program made up to hold
524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12
to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

- **Speed:** 115 to 168 KB/s on the 4 processors, the long documents the slowest, and 75 to 105 for 8.5.0 in turn with it. At those rates of
  web text 50 GB would take three to five days. Not run beyond 11.8 MB: not verified. The page's engine (WebAssembly) read 1,000,000 bytes
  in 21.4 and 22.9 s at 222 and 228 MiB on one thread under Node.js; 8.5.0's took 30 to 35 s at 571 to 587 MiB on another day. In a browser it
  reads on up to 4 threads more, and the page stays usable: over 300 KB its longest pause was 28 ms, where 8.5.0's stood still for 6.4 s.
- **Long headings:** a table of contents of 231 words, nearly all capitalized, is one sentence no linkage links whole:
  reading it alone takes 8 s and 605 MiB (measured with 6.2.0).

Release 8.5.0, the native executable, 4 processors, `ingest --rows`, with nothing else running, and 8.4.0 in turn with it (two runs each of the
first text, one of the others):

| Text | Read and written | 8.4.0 | Peak memory | 8.4.0 | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 14.9 and 15.4 s | 14.2 and 15.8 s | 644 MiB | 613 and 616 MiB | 578,796 | 1/3.5 | 49,687 | 29,106 | 0 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 41.9 s | 44.8 s | 821 MiB | 827 MiB | 794,284 | 1/3.9 | 71,749 | 37,940 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 99.0 s | 100.1 s | 810 MiB | 754 MiB | 2,882,099 | 1/3.7 | 265,230 | 124,337 | 0 |

It keeps 2% fewer facts of the same texts than 8.4.0 (50,613, 73,100 and 269,938), as it reads fewer wrongly (below).

| | 8.5.0 | 8.4.0 |
|---|---:|---:|
| The executable, without the grammar | 4,579,344 bytes | 4,513,808 bytes |
| Its start (`meaning version`, the median of 20, three times) | 3.7 to 4.0 ms | 3.3 to 3.4 ms |
| The page's engine (WebAssembly), compressed | 1,358,067 bytes | 1,340,131 bytes |
| The grammar | 3,449,245 bytes | 3,325,685 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, both releases on the program
8.5.0 wrote:

| Question to `serve` | 8.5.0 | 8.4.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 3.8 to 3.9 s | 3.5 to 4.2 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 20 ms | 2 to 23 ms |
| `path dog animal`, `path cat animal` | 0.4 to 1.0 ms | 0.4 to 0.7 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.4 to 2 ms | 0.3 to 3 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.3 to 9 ms | 0.2 to 8 ms |
| `findings`, and `findings` again | 651 to 780 ms, then under 1 ms | 683 to 821 ms, then under 1 ms |
| Peak memory | 284 to 302 MiB | 293 to 304 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.6 to 1.0 s and 119 to 128 MiB on that program (the median of 3 each;
8.4.0 0.6 to 1.1 s and 118 to 129 MiB). So holding the program pays from about the sixth question on.

In the page's engine (WebAssembly, one thread, under Node.js, one run) the first question to the 10.7 MB program took 5.2 s with 8.4.0, at
326 MiB, and the next ones 0.7 to 30 ms, the first `findings` 0.6 s. A program made up to hold
524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12
to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

- **Speed:** 73 to 136 KB/s on the 4 processors, the long documents the slowest, and 68 to 142 for 8.4.0 in turn with it; the machine is shared,
  and 8.4.0 read at 56 to 93 KB/s on it earlier the same day. At those rates of web text 50 GB would take four to seven days. Not run
  beyond 11.8 MB: not verified. The page's engine
  (WebAssembly, one thread, under Node.js) read 1,000,000 bytes in 30.4 to 35.3 s at 571 to 587 MiB, 8.4.0's in 29.2 to 31.6 s at 549 to 561 MiB (four runs each).
- **Long headings:** a table of contents of 231 words, nearly all capitalized, is one sentence no linkage links whole:
  reading it alone takes 8 s and 605 MiB (measured with 6.2.0).

Release 8.4.0, the native executable, 4 processors, `ingest --rows`, with nothing else running, and 8.3.0 in turn with it (two runs each of the
first text, one of the others):

| Text | Read and written | 8.3.0 | Peak memory | 8.3.0 | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 21.7 and 22.3 s | 21.5 and 23.1 s | 613 MiB | 613 MiB | 583,212 | 1/3.5 | 50,613 | 29,072 | 0 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 54.7 s | 60.0 s | 791 MiB | 751 MiB | 802,646 | 1/3.8 | 73,100 | 37,971 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 122.0 s | 124.0 s | 803 MiB | 774 MiB | 2,910,245 | 1/3.7 | 269,938 | 124,127 | 0 |

8.4.0 reads as 8.3.0 does: the three files are the same byte for byte. The machine is shared and was slower than earlier that day, when
8.3.0 read the 10.7 MB in 93.4 and 106.0 s.

| | 8.4.0 | 8.3.0 |
|---|---:|---:|
| The executable, without the grammar | 4,513,808 bytes | 4,509,712 bytes |
| Its start (`meaning version`, the median of 20, three times) | 4.1 to 4.4 ms | 4.2 to 4.3 ms |
| The page's engine (WebAssembly), compressed | 1,340,131 bytes | 1,337,029 bytes |
| The grammar | 3,325,685 bytes | 3,325,685 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, both releases on the same
program:

| Question to `serve` | 8.4.0 | 8.3.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 4.1 to 4.8 s | 6.2 to 6.3 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 28 ms | 2 to 24 ms |
| `path dog animal`, `path cat animal` | 0.5 to 0.8 ms | 0.5 to 0.9 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.4 to 3 ms | 0.4 to 5 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.3 to 10 ms | 0.3 to 10 ms |
| `findings`, and `findings` again | 797 to 829 ms, then under 1 ms | 765 to 923 ms, then under 1 ms |
| Peak memory | 280 to 299 MiB | 383 to 389 MiB |

1,389 questions of every kind (852 to the 2 MB program, 537 to the 10.7 MB one) are answered the same by both, letter for letter.

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.8 to 1.5 s and 120 to 130 MiB on that program (the median of 3 each;
8.3.0 0.8 to 1.4 s and 120 to 135 MiB). So holding the program pays from about the fifth question on.

In the page's engine (WebAssembly, one thread, under Node.js, one run) the first question to the 10.7 MB program took 5.2 s, at 326 MiB, and
the next ones 0.7 to 30 ms, the first `findings` 0.6 s; with 8.3.0 the first took 8.4 s, at 424 MiB. A program made up to hold
524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12
to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

- **Speed:** 56 to 93 KB/s on the 4 processors, the long documents the slowest, and 51 to 94 for 8.3.0 in turn with it. At those of web text
  50 GB would take six to seven days. Not run beyond 11.8 MB: not verified. The page's engine
  (WebAssembly, one thread, under Node.js) read 1,000,000 bytes in 35.4 s at 563 MiB, 8.3.0's in 34.9 s at 553 MiB (one run each).
- **Long headings:** a table of contents of 231 words, nearly all capitalized, is one sentence no linkage links whole:
  reading it alone takes 8 s and 605 MiB (measured with 6.2.0).

Release 8.3.0, the native executable, 4 processors, `ingest --rows`, with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 19.0 to 21.3 s (3 runs) | 613 MiB | 583,212 | 1/3.5 | 50,613 | 29,072 | 0 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 41.8 s (1 run) | 877 MiB | 802,646 | 1/3.8 | 73,100 | 37,971 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 93.4 and 106.0 s (2 runs) | 756 and 769 MiB | 2,910,245 | 1/3.7 | 269,938 | 124,127 | 0 |

In turn on the same machine 8.2.0 read the 2 MB in 20.2 to 20.6 s (3 runs), the six documents in 41.8 s and the 10.7 MB in 91.4 and
92.4 s, at 598, 679 and 751 to 832 MiB.

| | 8.3.0 | 8.2.0 |
|---|---:|---:|
| The executable, without the grammar | 4,509,712 bytes | 4,497,424 bytes |
| Its start (`meaning version`, the median of 20, three times) | 3.8 to 4.0 ms | 3.8 to 4.0 ms |
| The page's engine (WebAssembly), compressed | 1,337,029 bytes | 1,332,086 bytes |
| The grammar | 3,325,685 bytes | 3,279,961 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, each release on the program
it wrote:

| Question to `serve` | 8.3.0 | 8.2.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 5.1 to 5.3 s | 5.2 to 5.4 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 22 ms | 2 to 22 ms |
| `path dog animal`, `path cat animal` | 0.4 to 3 ms | 0.4 to 0.7 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.4 to 3 ms | 0.3 to 3 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.3 to 9 ms | 0.3 to 9 ms |
| `findings`, and `findings` again | 773 to 804 ms, then under 1 ms | 677 to 705 ms, then under 1 ms |
| Peak memory | 379 to 389 MiB | 376 to 384 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.6 to 1.1 s and 120 to 134 MiB on that program (the median of 3 each;
8.2.0 0.7 to 1.2 s and 117 to 135 MiB). So holding the program pays from about the eighth question on.

In the page's engine (WebAssembly, one thread, under Node.js, one run) the first question to the 10.7 MB program took 7.4 s, at 422 MiB, and
the next ones 0.6 to 26 ms, the first `findings` 0.5 s. A program made up to hold
524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12
to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

- **Speed:** 95 to 115 KB/s on the 4 processors, 98 to 117 for 8.2.0 on the same day. At those rates 50 GB would
  take five to six days. Not run beyond 11.8 MB: not verified. The page's engine (WebAssembly, one thread, under
  Node.js) read 1,000,000 bytes in 30.2 s at 546 MiB (one run).

Release 8.2.0, the native executable, 4 processors, `ingest --rows`, with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 18.1 to 22.8 s (4 runs) | 597 MiB | 584,093 | 1/3.5 | 50,731 | 29,009 | 0 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 66.2 s (1 run) | 765 MiB | 787,318 | 1/3.9 | 72,936 | 37,791 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 114.0 s (1 run) | 807 MiB | 2,902,917 | 1/3.7 | 269,590 | 123,406 | 0 |

In turn on the same machine, slow that day as it is shared, 8.1.0 read the 2 MB in 18.4 to 20.5 s (3 runs) and the 10.7 MB in 108.9 s, at 597
and 832 MiB: telling which word a phrase belongs to takes no time that shows. The program holds 24,983 facts fewer of the 10.7 MB (8.5%): those of the other word.

| | 8.2.0 | 8.1.0 |
|---|---:|---:|
| The executable, without the grammar | 4,497,424 bytes | 4,452,368 bytes |
| Its start (`meaning version`, the median of 20, three times) | 4.2 to 4.3 ms | 4.6 to 4.7 ms |
| The page's engine (WebAssembly), compressed | 1,332,086 bytes | 1,317,381 bytes |
| The grammar | 3,279,961 bytes | 3,192,533 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, each release on the program
it wrote:

| Question to `serve` | 8.2.0 | 8.1.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 5.7 to 6.1 s | 6.1 to 6.4 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 24 ms | 3 to 37 ms |
| `path dog animal`, `path cat animal` | 0.4 to 0.9 ms | 0.4 to 1.3 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.3 to 4 ms | 0.4 to 3 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.4 to 12 ms | 0.5 to 11 ms |
| `findings`, and `findings` again | 771 to 881 ms, then under 1 ms | 811 to 1,008 ms, then under 1 ms |
| Peak memory | 381 to 387 MiB | 398 to 416 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.7 to 1.3 s and 117 to 135 MiB on that program (the median of 3 each;
8.1.0 0.8 to 1.3 s and 129 to 144 MiB). So holding the program pays from about the eighth question on.

In the page's engine (WebAssembly, one thread, under Node.js) the first question to the 2 MB program took 1.8 and 2.0 s and to the 10.7 MB
one 9.4 s (one run), at 195 to 214 and 413 to 415 MiB, and the next ones 0.3 to 37 ms, the first `findings` 0.8 s. A program made up to hold
524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12
to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

- **Speed:** 89 to 112 KB/s on the 4 processors, 98 to 110 for 8.1.0 on the same day and 119 to 126 on another. At those rates 50 GB would
  take about six days. Not run beyond 11.8 MB: not verified. The page's engine (WebAssembly, one thread, under
  Node.js) read 1,000,000 bytes in 34.0 s at 533 MiB, 8.1.0 just before it in 33.1 s at 538 MiB (another run of 8.2.0 took 44.4 s).

Release 8.1.0, the native executable, 4 processors, `ingest --rows`, with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 16.0 and 16.4 s (2 runs) | 597 MiB | 622,252 | 1/3.2 | 55,360 | 29,418 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 89.6 s (1 run) | 761 MiB | 3,115,046 | 1/3.4 | 294,573 | 125,173 | 0 |

Both files are 8.0.0's, byte for byte. In turn on the same machine 8.0.0 read the 2 MB in 15.5 and 16.0 s and the 10.7 MB in 92.4 s, at 786 MiB.

| | 8.1.0 | 8.0.0 |
|---|---:|---:|
| The executable, without the grammar | 4,452,368 bytes | 4,431,888 bytes |
| Its start (`meaning version`, the median of 20, three times) | 3.8 to 3.9 ms | 3.8 to 4.0 ms |
| The page's engine (WebAssembly), compressed | 1,317,381 bytes | 1,314,118 bytes |
| The grammar | 3,192,533 bytes | 3,192,533 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, both releases on the
same program:

| Question to `serve` | 8.1.0 | 8.0.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 5.4 to 6.0 s | 5.8 to 6.0 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 29 ms | 2 to 29 ms |
| `path dog animal`, `path cat animal` | 0.5 to 0.8 ms | 0.9 to 2.7 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.3 to 3 ms | 0.3 to 4 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.3 to 9 ms | 0.5 to 10 ms |
| `findings`, and `findings` again | 762 to 900 ms, then under 1 ms | 793 to 860 ms, then under 1 ms |
| Peak memory | 399 to 404 MiB | 392 to 394 MiB |

300 paths between names drawn from that program took 0.5 ms in the median and 2.7 ms at most, with 8.0.0 2.0 and 13.7 ms. Each has as
many facts as before; 165 go by other facts, as several ways are as short. For them the space holds 17,706 edges more, 329,970 in all.
1,868 other questions of every kind have the answers they had.

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.7 to 1.3 s and 129 to 145 MiB on that program (the median of 3 each;
8.0.0 as long, at 131 to 165 MiB). So holding the program pays from about the eighth question on. 120 of those paths, each asked that
way, are the ones the whole program gives; of 8.0.0 201 questions of every kind were compared so. `space`, which places all of it, took
6.3 and 6.6 s and 436 MiB with 8.0.0. Merging a branch of the 2 MB into one of the 10.7 MB took 2.3 s with 8.0.0.

In the page's engine (WebAssembly, one thread, under Node.js, two runs each) the first question to the 2 MB program took 1.6 and 1.7 s
and to the 10.7 MB one 8.6 s, at 183 to 197 and 432 to 448 MiB (8.0.0, one run on the 10.7 MB: 8.6 s, 436 MiB), and the next ones 0.3 to
35 ms, the first `findings` 0.6 s. A path (`path dog water`) took 3.6 ms there and 1.1 ms again, with 8.0.0 8.5 and 5.8 ms. A program
made up to hold 524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the
first question and 12 to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

- **Speed:** 119 to 126 KB/s on the 4 processors; 8.0.0 measured 106 to 123 before, as the machine is shared. At those rates 50 GB would
  take about five days. Not run beyond 11.8 MB: not verified. The page's engine (WebAssembly, one thread, under
  Node.js) read 1,000,000 bytes in 33.2 s at 531 MiB (one run; 8.0.0 31.6 s at 527 MiB, on another day).

Release 8.0.0, the native executable, 4 processors, `ingest --rows`, with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 16.4 to 18.7 s (3 runs) | 597 MiB | 622,252 | 1/3.2 | 55,360 | 29,418 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 91.4 and 101.2 s (2 runs) | 767 and 903 MiB | 3,115,046 | 1/3.4 | 294,573 | 125,173 | 0 |

It reads as 7.6.0 does, and the file holds 3,247 more places, where other texts say a fact, and where the texts start: 0.6% more. In turn
on the same machine 7.6.0 read the 2 MB in 17.6 and 18.5 s and the 10.7 MB in 99.4 and 99.7 s, at 758 and 762 MiB.

| | 8.0.0 | 7.6.0 |
|---|---:|---:|
| The executable, without the grammar | 4,431,888 bytes | 4,309,008 bytes |
| Its start (`meaning version`, the median of 20, three times) | 3.4 to 3.5 ms | 3.5 to 3.7 ms |
| The page's engine (WebAssembly), compressed | 1,314,118 bytes | 1,272,615 bytes |
| The grammar | 3,192,533 bytes | 3,192,533 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, each release on the
program it wrote:

| Question to `serve` | 8.0.0 | 7.6.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 5.5 to 5.6 s | 5.3 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 22 ms | 2 to 30 ms |
| `path dog animal`, `path cat animal` | 1 to 3 ms | 1 to 2 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.3 to 3 ms | 0.3 to 3 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.5 to 9 ms | 0.4 to 4 ms |
| `findings`, and `findings` again | 781 to 810 ms, then under 1 ms | 532 to 566 ms, then under 1 ms |
| Peak memory | 392 to 411 MiB | 377 to 382 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.7 to 1.3 s and 134 to 166 MiB on that program (the median of 3 each;
7.6.0 0.6 to 1.2 s and 132 to 144 MiB): telling the names of each text apart takes a walk over the facts, and a denial is looked up
in each text that uses its names. `space`, which places all of it, takes 6.3 and 6.6 s and 436 MiB. So holding the program pays from about
the eighth question on. 201 questions of every kind drawn from that program have the same answer from the whole of it as from the part.
Merging a branch of the 2 MB into one of the 10.7 MB takes 2.3 s (7.6.0 1.9 s): each place where both say a fact is kept.

In the page's engine (WebAssembly, one thread, under Node.js, two runs each in turn) the first question to the 2 MB program took 1.8 s
and to the 10.7 MB one 9.0 and 9.6 s, at 196 to 207 and 419 to 427 MiB (7.6.0: 1.7 s, 8.9 and 9.0 s, 174 to 193 and 397 to 401 MiB),
and the next ones 0.3 to 36 ms, the first `findings` 0.7 s (7.6.0 0.5 s). A program made up to hold 524,288 facts, the most held whole,
took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12 to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

Speed: 106 to 123 KB/s on the 4 processors: the machine is shared. At those rates 50 GB would
take about five days. Not run beyond 11.8 MB: not verified. The page's engine (WebAssembly, one thread, under
Node.js) read 1,000,000 bytes in 31.6 s at 527 MiB, 7.6.0 in 33.6 s (one run each).

Release 7.6.0, the native executable, 4 processors, `ingest --rows`, with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 16.5 to 21.5 s (4 runs) | 597 MiB | 620,820 | 1/3.3 | 55,360 | 29,418 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 90.9 to 105.1 s (3 runs) | 732 to 768 MiB | 3,095,603 | 1/3.5 | 294,573 | 125,173 | 0 |

Lists of actions and pronouns give 6.9% more facts of the 10.7 MB, in a file 5.8% larger; 12,081 facts say whose something is, 5,762 in
7.5.0. In turn on the same machine 7.5.0 read the 2 MB in 16.0 to 20.4 s and the 10.7 MB in 88.8 to 92.6 s: on the 2 MB 7.6.0 took 2 to 9%
longer, on the 10.7 MB 14 and 18% when it ran first and 2% less when it ran second.

| | 7.6.0 | 7.5.0 |
|---|---:|---:|
| The executable, without the grammar | 4,309,008 bytes | 4,153,360 bytes |
| Its start (`meaning version`, the median of 20, three times) | 3.5 to 3.9 ms | 4.2 to 4.6 ms |
| The page's engine (WebAssembly), compressed | 1,272,615 bytes | 1,231,364 bytes |
| The grammar | 3,192,533 bytes | 3,136,207 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, each release on the
program it wrote:

| Question to `serve` | 7.6.0 | 7.5.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 5.1 to 5.2 s | 4.7 to 4.8 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 29 ms | 2 to 19 ms |
| `path dog animal`, `path cat animal` | 1 to 2 ms | 1 to 2 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.3 to 2 ms | 0.3 to 2 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.3 to 4 ms | 0.3 to 4 ms |
| `findings`, and `findings` again | 475 to 492 ms, then under 1 ms | 425 to 495 ms, then under 1 ms |
| Peak memory | 383 to 391 MiB | 369 to 374 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.6 to 1.1 s and 132 to 143 MiB on that program (the median of 3 each);
`space`, which places all of it, 5.8 s and 424 MiB (one run). So holding the program pays from about the ninth question on.

In the page's engine (WebAssembly, one thread, under Node.js) the first question to the 2 MB program took 1.7 s and to the 10.7 MB one
8.7 and 9.6 s, at 189 to 194 and 406 to 408 MiB, and the next ones 0.3 to 30 ms (measured with 7.5.0). A program made up to hold 524,288
facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12 to
77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

Release 7.5.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 19.2 s | 585 MiB | 589,523 | 1/3.4 | 51,839 | 28,908 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 94.8 s | 739 MiB | 2,926,518 | 1/3.7 | 275,456 | 123,125 | 0 |

Both files are 7.4.0's, byte for byte. In turn on the same machine 7.5.0 read the 2 MB in 18.2 and 18.8 s, 7.4.0 in 16.9 and 19.3 s.

Conforma 3.7.0 links a program with the parts of its runtime that it uses, and its spaces take less memory:

| | 7.5.0 | 7.4.0 |
|---|---:|---:|
| The executable, without the grammar | 4,153,360 bytes | 8,247,768 bytes |
| Its start (`meaning version`, the median of 20, three times) | 4.2 to 4.6 ms | 80 to 91 ms |
| The page's engine (WebAssembly), compressed | 1,235,139 bytes | 1,676,504 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 12 times, in 6 processes, both releases in turn on
the same machine:

| Question to `serve` | 7.5.0 | 7.4.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 5.5 to 6.2 s | 5.8 to 6.5 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 25 ms | 2 to 29 ms |
| `path dog animal`, `path cat animal` | 1 to 3 ms | 1 to 4 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.3 to 3 ms | 0.3 to 4 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.2 to 9 ms | 0.4 to 6 ms |
| `findings`, and `findings` again | 450 to 661 ms, then under 1 ms | 525 to 806 ms, then under 1 ms |
| Peak memory | 368 to 377 MiB | 471 to 490 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.6 to 1.1 s and 128 to 138 MiB on that program (the median of 3 each;
7.4.0 0.8 to 1.4 s and 168 to 181 MiB); `space`, which places all of it, 6.0 s and 409 MiB (one run; 7.4.0 6.8 s and 561 MiB). So
holding the program pays from about the ninth question on.

In the page's engine (WebAssembly, one thread, under Node.js, two runs each in turn) the first question to the 2 MB program took 1.7 s
and to the 10.7 MB one 8.7 and 9.6 s, at 189 to 194 and 406 to 408 MiB (7.4.0: 1.9 s, 10.1 and 12.0 s, 228 to 250 and 483 to 501 MiB),
and the next ones 0.3 to 30 ms. A program made up to hold 524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of
550,832, asked part by part, 2.7 s for the first question and 12 to 77 ms for the next.

Release 7.4.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 17.6 s | 609 MiB | 589,523 | 1/3.4 | 51,839 | 28,908 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 90.7 s | 797 MiB | 2,926,518 | 1/3.7 | 275,456 | 123,125 | 0 |

The files are 2.6 to 2.7% larger than 7.3.0's, for the marks of what is said of only some.

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, both releases in turn on
the same machine, each on the program it wrote; Conforma 3.6.0 puts things in the space faster than 3.5.0:

| Question to `serve` | 7.4.0 | 7.3.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 5.4 to 6.1 s | 7.3 to 7.4 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 10 ms | 2 to 12 ms |
| `path dog animal`, `path cat animal` | 1 to 3 ms | 1 to 4 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.5 to 3 ms | 0.7 to 4 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.4 to 5 ms | 0.5 to 6 ms |
| `findings`, and `findings` again | 477 to 537 ms, then under 1 ms | 553 to 617 ms, then under 1 ms |
| Peak memory | 476 to 488 MiB | 582 to 607 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.7 to 1.2 s and 168 to 181 MiB on that program (the median of 3 each;
7.3.0 0.7 to 1.3 s); `space`, which places all of it, 6.0 s and 561 MiB (one run; 7.3.0 8.3 s and 583 MiB). So holding the program
pays from about the eighth question on.

In the page's engine (WebAssembly, one thread, under Node.js, one run each) the first question to the 2 MB program took 1.6 s and to the
10.7 MB one 8.8 s, at 251 and 505 MiB (7.3.0: 2.8 and 12.7 s, 250 and 509 MiB), and the next ones 0.3 to 24 ms. A program made up to hold
524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question
and 12 to 77 ms for the next.

Release 7.3.0, the native executable, 4 processors. Reading is 7.2.0's: the 2 MB text took 19.3 s with 7.3.0 and gave the same
file, byte for byte (its table is below).

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, both releases on the
same machine:

| Question to `serve` | 7.3.0 | 7.2.0 |
|---|---:|---:|
| the program read, and put in the space by 7.3.0, before the first answer | 7.5 to 8.5 s | 0.8 to 0.9 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 21 ms | 21 to 67 ms |
| `path dog animal`, `path cat animal` | 1 to 3 ms | 19 to 25 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 1 to 3 ms | 19 to 105 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.3 to 5 ms | 9 to 98 ms |
| `findings`, and `findings` again | 544 to 614 ms, then under 1 ms | 675 to 728 ms, then 5 to 11 ms |
| Peak memory | 582 to 587 MiB | 233 to 252 MiB |

Holding the program costs about 7 seconds once and 350 MiB for as long as it is held, so it pays when many questions follow. Of the 7.5 s it takes to put the program in
(the median of 3), its 123,144 names take 2.7 s, the wordings 2.0 s, the facts 1.2 s, the tree 0.8 s and the stems 0.6 s; most of that is
Conforma linking the entries. The slowest question of 537 was `find ? of ?`, 0.8 s.

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.6 to 1.3 s and 156 to 186 MiB on that program (the median of 3 each), as
with 7.2.0; `space`, which places all of it, 8.6 s and 614 MiB (one run).

In the page's engine (WebAssembly, one thread, under Node.js, one run each) the first question to the 2 MB program took 2.8 s and to the
10.7 MB one 12.7 s, at 250 and 509 MiB, and the next ones 0.2 to 29 ms. A program made up to hold 524,288 facts, the most held whole, took
27 s and 728 MiB; one of 550,832, asked part by part, 2.7 s for the first question and 12 to 77 ms for the next.

Release 7.2.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 18.2 s | 609 MiB | 574,270 | 1/3.5 | 51,836 | 28,912 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 95.1 s | 779 MiB | 2,851,998 | 1/3.8 | 275,416 | 123,144 | 0 |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) takes 0.6 to 1.2 s and 164 to 187 MiB on the 10.7 MB program (the median of 5 each); `space`, which
places all of it, 9.2 s and 617 MiB (one run).

`meaning serve` keeps the program and what is compiled from it. On the same 10.7 MB, each question 6 times, in 3 processes:

| Question to `serve` | 7.2.0 |
|---|---:|
| the first, which reads and compiles the program | 728 to 790 ms |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 20 to 57 ms |
| `path dog animal`, `path cat animal` | 16 to 27 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 19 to 95 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 9 to 48 ms |
| `findings`, and `findings` again | 556 to 669 ms, then 5 to 17 ms |

Against the releases before, in turn on the same machine: 1,500,000 bytes took 12.7 s to read with 7.0.0 and with 7.1.0, the faster of
two runs each; 7.2.0 takes as long as 7.1.0 and writes the same file, byte for byte. A question in a process of its own also works out
which nouns are made of which words, which 7.2.0 does with fewer passes: `ask infection` on 11.8 MB took 0.62 s with 7.0.0, 0.88 s with
7.1.0 and 0.72 s with 7.2.0 (the median of 14 each, in turn), `find ? produces ?` 1.21 s with 7.1.0 and 0.86 s with 7.2.0 (of 5 each).

Release 7.0.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 16.0 s | 608 MiB | 574,043 | 1/3.5 | 51,834 | 28,912 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 96.4 s | 776 MiB | 2,850,432 | 1/3.8 | 275,387 | 123,144 | 0 |

A question in a process of its own (`ask water`, `ask dog`, `path dog animal`, `impact water`, `find ? cause cancer`, `findings`)
takes 0.6 to 1.4 s and 144 to 166 MiB on the 10.7 MB program; `space`, which places all of it, 10.6 s and 551 MiB (6.10.0:
10.4 s and 399 MiB, without the kinds of link).

`meaning serve` keeps the program and what is compiled from it. On the same 10.7 MB, 7.0.0 and 6.10.0 in turn, twice each:

| Question to `serve` | 7.0.0 | 6.10.0 |
|---|---:|---:|
| the first, which reads and compiles the program | 531 and 694 ms | 622 and 716 ms |
| `ask dog`, `ask bacteria`, `ask city` | 28 to 44 ms | 261 to 410 ms |
| three `path` questions | 5 to 40 ms | 156 to 247 ms |
| three `impact` questions | 17 to 27 ms | 451 to 620 ms |
| three `find` questions | 7 to 58 ms | has no `find` |
| `findings`, and `findings` again | 529 and 595 ms, then 6 ms | 512 to 756 ms |

The page's engine under Node.js read 1,000,000 bytes in 35.6 s at 531 MiB.

Release 6.10.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 13.8 s | 606 MiB | 574,043 | 1/3.5 | 51,834 | 28,912 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 91.1 s | 771 MiB | 2,850,432 | 1/3.8 | 275,387 | 123,144 | 0 |

A question on the 10.7 MB program took 0.6 to 1.2 s at 132 to 182 MiB, `space` 10.4 s at 399 MiB; the page's engine under Node.js
read 1,000,000 bytes in 30.0 s at 518 MiB.

Release 6.9.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 16.0 s | 606 MiB | 573,761 | 1/3.5 | 51,815 | 28,904 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 81.5 s | 878 MiB | 2,849,541 | 1/3.8 | 275,350 | 123,128 | 0 |

A question on the 10.7 MB program took 0.6 to 1.0 s at 129 to 182 MiB, `space` 9.2 s at 373 MiB; the page's engine under Node.js
read 1,000,000 bytes in 26.2 s at 539 MiB.

Release 6.8.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 15.8 s | 606 MiB | 573,689 | 1/3.5 | 51,864 | 28,915 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 81.9 s | 756 MiB | 2,850,675 | 1/3.8 | 275,687 | 123,184 | 0 |

A question on the 10.7 MB program took 0.4 to 0.8 s at 129 to 159 MiB, `space` 5.2 s at 347 MiB; the page's engine under Node.js
read 1,000,000 bytes in 26.0 s at 572 MiB.

Release 6.7.0, the native executable, 4 processors, `ingest --rows`, one run each:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 19.2 s | 605 MiB | 571,890 | 1/3.5 | 51,669 | 28,896 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 110.7 s | 736 MiB | 2,840,302 | 1/3.8 | 274,654 | 123,102 | 0 |

Run again on the day 6.8.0 was measured, the 10.7 MB took it 82.3 s: the machine is shared, and its speed differs by that much from
one day to another. A question on the 10.7 MB program took 0.6 to 1.2 s at 131 to 159 MiB; the page's engine under Node.js read
1,000,000 bytes in 41.0 s at 542 MiB.

Release 6.6.0, the native executable, 4 processors, `ingest --rows`, one run each:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 18.2 s | 605 MiB | 490,362 | 1/4.1 | 43,784 | 26,821 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 107.9 s | 785 MiB | 2,434,530 | 1/4.4 | 232,326 | 114,491 | 0 |

A question on the 10.7 MB program took 0.4 to 0.8 s at 101 to 136 MiB; the page's engine under Node.js read 1,000,000 bytes in
39.4 s at 538 MiB.

Release 6.0.0 stopped storing the space a program's facts expand into; what that
does to a question was measured with it, on the program it read from the same 10.7 MB and on one of 1,800,156 facts read by 5.3.0's reader from
99,291,292 bytes (131,142,370 bytes with its space, 16,619,508 without):

| Program | With the space stored | Without |
|---|---:|---:|
| 200,568 facts, every question | 1.6 to 1.8 s, 328 to 342 MiB | 0.4 to 1.0 s, 94 to 119 MiB |
| 1,800,156 facts, `ask` and `path` | 11.2 to 14.0 s, 2,234 to 2,236 MiB | 3.4 to 4.0 s, 492 to 728 MiB |
| 1,800,156 facts, `impact`, `findings` | not measured | 4.6 s, 17.2 s |

- **What is lost:** speed on a large program when one process answers many questions. With `meaning serve` on the 1,800,156
  facts the first question took 9.8 s with the space and 3.4 s without, but each `ask`, `path` or `impact` after it 0.6 to
  1.5 s with and 1.2 to 2.5 s without, and `findings` 6.3 s with and 14.9 s without. On the 200,568 facts the questions after
  the first took 0.08 to 0.22 s with and 0.09 to 0.58 s without.
- **The answers are the same:** `ask` of eight names with no limit, `path`, `impact` and `findings` gave the same lines as
  a build of the same reader that stored the space, on a file it wrote; `ask` lists some in another order.

Release 5.0.0, which reads with the grammar: the 1 GiB of FineWeb-Edu below (`ingest --rows`, the native executable, 4
processors, `--threads 8`) took 1,159 s and gave a program of 128,482,600 bytes (1/8 of the text): 15,513,228 facts kept of
20,427,246 read, none let go, 3,015,042 names (1,827,639 kinds, 1,187,403 individuals). Release 4.3 read the same text in
51.5 s into 183,677 facts (1/538). Of 2,000,000 of the facts, 945,783 are a noun's prepositional phrase (`nmod`: "of" 381,109,
"in" 116,438, "for" 66,671), 251,894 a verb's object, 215,721 appositions and 383,318 a verb's other phrases. The container
held 1.89 GiB when looked at 18 minutes in; its peak was not measured. A program of more than 2,097,152 facts is written
without its space, so this one is. Not measured: the page's engine at this size, and the 10 GiB.

Release 5.1.0, which stores every name as an entry of the space and every fact between two names as an edge of it: the first
99,291,292 bytes of the same text (`ingest --rows --commit-bytes 2000000000`, so the program is compiled once, at the end),
the executable, 4 processors, one run each. 1,660,970 facts, 437,699 names; the answers of `ask student`, `ask dog`,
`path dog student`, `path water plant`, `impact water` and `impact child` are the same from both releases.

| Release | Read and compiled | Peak memory | Program bytes | Entries of the space | A question | Its peak memory |
|---|---:|---:|---:|---:|---:|---:|
| 5.0.0 | 150.5 s | 1,238 MiB | 30,154,340 | 89,404 (the spheres) | 2.4 to 5.0 s | 484 to 739 MiB |
| 5.1.0 | 160.4 s | 2,129 MiB | 89,576,415 | 438,150 (every name) | 7.6 to 9.0 s | 1,598 MiB |

A question in 5.1.0 loads the whole space, edges and all, where 5.0.0 loaded the spheres and read the facts it needed; of the
149 MB the space and its trees take unpacked, the entries are 87 MB (198 bytes each) and the edges 21 MB. Not measured: the
page's engine, and the 1 GiB.

Release 5.2.0, which keeps the grammar in the store: the same 99,291,292 bytes, one run, read and compiled in 184.5 s at a
peak of 2,184 MiB, into a program of 89,576,450 bytes (35 more than 5.1.0's: the source names its grammar) with the same
1,660,970 facts and 437,699 names, and the grammar, 24,315,256 bytes, kept once beside it. Hashing and keeping the grammar
added 0.25 to 0.31 s to a `put` of a small text (462 and 512 ms in 5.1.0, 715 and 820 ms in 5.2.0, two runs each).

Release 5.3.0, which reads by the English definitions (`src/engine/english.conforma`) and the Link Grammar dictionary's word
classes instead of the grammar learned from the treebank, the executable, 4 processors, one run each:

| Text | Read and compiled | Peak memory | Program bytes | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|
| the first 99,291,292 bytes, compiled with its space | 89.8 s | 2,548 MiB | 131,142,370 | 1,800,156 | 686,827 | 0 |
| 1 GiB (1,073,743,240 bytes), without its space | 364.9 s | 5,454 MiB | 81,738,202 | 9,553,237 | 2,140,457 | 8,388,750 |

- **Speed:** the 1 GiB is read in 365 s, where 5.0's grammar took 1,159 s; the definitions alone read 1.52 MB/s on one
  thread (11,909,887 bytes in 7.8 s).
- **Facts let go:** the 1 GiB gives 20,893,325 facts read, about 17.9 million of them different, more than twice
  `--track-max` (8,388,608): past that, the facts that come first in a fixed order are kept and the rest let go, as item 2 of
  "How it works" says. Raise `--track-max` to keep them, with the memory that takes; not measured.
- **Questions on the 99 MB:** `ask student`, `ask dog`, `path dog student` and `impact water` took 8.6 to 10.8 s each, at
  2,232 MiB, loading the whole space.

Native build (`docker build --target tools`), a machine of 4 processors. Release 4.0, with the 1/1000 budget it enforced:

| Text | Text bytes | Program bytes | Facts kept | Time | Peak memory |
|---|---:|---:|---:|---:|---:|
| synthetic, dense with distinct facts | 52,428,828 | 52,411 | 6,165 | 8.0 s | 171 MB |
| synthetic, tests/cli.sh | 9,980,298 | 9,952 | - | - | - |
| FineWeb-Edu samples (28 documents) | 536,134 | 1,228 | 54 | - | - |

Reading 10 MiB of the dense text took 3.2 s on no extra thread and 2.3 s with `--threads 8`. Peak memory grows with the facts
held (at most twice `--track-max`), not with the text. Larger inputs (50 GB) were not run: not
verified.

1 GiB of FineWeb-Edu (the first 225,303 documents of sample-10BT, 1,073,743,240 bytes of text as JSON lines, `--rows`), the
same machine: a program of 1,073,737 bytes (1/1000), 83,977 facts kept of 213,746 read, 91,346 names; the same file on every
run below.

| Path | Time | Time per 16 MiB | Memory |
|---|---:|---:|---:|
| executable, 4.0.0 | 44.9 s | - | 356 MiB at most |
| executable, read into the branch's program | 44.8 s | - | 295 MiB at most |
| executable, columns written item by item | 44.5 s, 42.6 s | - | 114 MiB, 116 MiB at most |
| page's engine under Node.js, 4.0.0 | 805.9 s | 1.5 s rising to 22.7 s | 839 MiB at the end |
| page's engine under Node.js, the log | 86.2 s | 1.3 s throughout | 340 MiB at the end |
| page's engine under Node.js, columns item by item | 84.3 s | 1.2-1.3 s throughout | 225 MiB at the end |

For the executable, the most memory the process held (getrusage); for the page's engine, the memory of the Node.js process
when the source was in (a WebAssembly memory only grows, so it holds the engine's most). The names' and facts' columns are
written and read item by item, in the bytes `pack` gives them: Conforma's `pack` makes a value of every item first, about 50
bytes of memory for each byte written (the facts' columns, 2.1 MB here, took 110 MB). Loading the 1 MB program (`verify`)
took 78 MiB and 0.4 s with `unpack`, 56 MiB and 0.2 s now. The runs above are before release 4.1.

Release 4.1: the facts held follow the budget, and the facts kept first are those that add no name. FineWeb-Edu as above
(1 GiB) and its first 2,247,425 documents (shards 0000-0003, 10,737,421,946 bytes of text, 10 GiB), the same machine:

| Text, path | Program bytes | Facts kept of distinct | Names | Time | Memory |
|---|---:|---:|---:|---:|---:|
| 1 GiB, executable | 1,072,498 (1/1001) | 115,420 of 183,677 | 65,613 | 52.1 s | 114 MiB at most |
| 10 GiB, executable | 10,737,250 (1/1000) | 1,184,744 of 1,576,916 | 502,608 | 564.4 s | 299 MiB reading, 782 MiB at most (writing) |
| 10 GiB, page's engine under Node.js | the same file | the same | the same | 1,098.5 s (1.2-1.9 s per 16 MiB) | 1,109 MiB at the end |

Before 4.1 the 1 GiB gave 83,977 facts and 91,346 names in 1,073,737 bytes, and the 10 GiB 133,705 facts and 118,194 names
in 1,578,155 bytes (1/6803): the facts held were bound at 131,072 whatever the text, and the order kept first what places
something, so the budget went on names said once. Against a program of every fact read from the 10 GiB (`--ratio 1`,
16,378,279 bytes), the 4.1 program holds 81-100% of the facts about each of 15 common names (water, dog, cancer, DNA, Paris
and others; median 90%); a program of the same bytes in the 4.0 order held 51-89% (median 59%).

Release 4.2: the trees from the reader's schema, the links Conforma's space keeps (`channels: grade`, `over`, `under`), the
spheres put in 4,096 to a message (`insert_caps`) and the smallest search graph. Questions on the 10 GiB program, the native
build on the same machine, each answer the same as 4.1's line for line:

| Question | 4.1 | 4.2 | Memory (4.2) |
|---|---:|---:|---:|
| `ask water` | 42.6 s | 13.6 s | 542 MiB at most |
| `ask dog` | 16.4 s | 8.2 s | 492 MiB at most |
| `ask Paris` | 6.8 s | 6.0 s | 472 MiB at most |
| `impact water` | 11.6 s | 5.8 s | 412 MiB at most |
| `path dog animal` | 2.4-2.8 s | 2.6-3.4 s | 412 MiB at most |
| `findings` | 2,858.5 s | 228.1 s | 774 MiB at most |

4.1's `findings` ran for part of its time beside other runs on the same 4 processors. With the default search graph
(`ef_construction` 200), stack samples of `ask water` were mostly the space building that graph for each sphere, which no
question searches (56.3 s, one sphere a message); with the smallest graph and batches, mostly Conforma linking each sphere
to the smallest spheres that hold it.

Release 4.3: no budget unless one is asked for (`--ratio N`), so every fact read is kept; the facts held in memory are capped
at 8,388,608 by the executable (a fact is let go only past twice that) and 1,048,576 by the page. The file is format 2: the
columns of objects, subjects and offsets stored a byte plane at a time, and offsets made coarser (`grain`) only when a budget
needs it. FineWeb-Edu as above, the same machine, built on Conforma 0.10.0:

| Text | Program bytes | Facts kept | Names | Let go | Time | Memory |
|---|---:|---:|---:|---:|---:|---:|
| 1 GiB, executable | 1,994,850 (1/538) | 183,677 | 157,639 | 0 | 51.5 s | 114 MiB at most |
| 10 GiB, executable | 16,057,321 (1/668.7) | 1,576,916 | 1,003,531 | 0 | 513.3 s | 294 MiB reading, 730 MiB at most (writing) |
| 10 GiB re-fit with `import --ratio 1000` | 10,737,406 (1/1000) | 1,366,254 | 689,089 | 210,662 | 74.7 s | 1,148 MiB at most |

Every fact of the 10 GiB took 16,378,279 bytes in format 1 (4.1, `--ratio 1`) and takes 16,057,321 in format 2. Held to
1/1000, 4.3 keeps 1,366,254 facts where 4.2 kept 1,184,744 in the same bytes, the offsets of provenance made coarser to a
4 KiB window (grain 12) before any fact was let go. The page's engine was not run on the 10 GiB for 4.3: not verified; past
1,048,576 different facts the page lets some go.

Questions on the 10 GiB program of every fact (1,576,916 facts, 1,003,531 names; 4.2's held 1,184,744 and 502,608), built
on Conforma 0.11.0, the same machine:

| Question | 4.2 | 4.3 | Memory (4.3) |
|---|---:|---:|---:|
| `ask water` | 13.6 s | 12.2 s | 676 MiB at most |
| `ask dog` | 8.2 s | 8.6 s | 606 MiB at most |
| `ask Paris` | 6.0 s | 8.8 s | 583 MiB at most |
| `impact water` | 5.8 s | 7.6 s | 583 MiB at most |
| `path dog animal` | 2.6-3.4 s | 4.2 s | 583 MiB at most |
| `findings` | 228.1 s | 162.5-181.6 s (three runs) | 955 MiB at most |

The answers differ from 4.2's: the program holds a third more facts. Built on Conforma 0.10.0, `findings` on this program
did its work and never exited: an actor of the space gave up its turn as a message came in and left it unrun (fixed in
Conforma 0.11.0). The asks gave the same answers line for line on both; on 0.11.0, `ask water` took 9.6-11.0 s where it took
16.4-17.8 s on 0.10.0 (three runs each, taking turns), a new sphere looking for what it holds from the sphere that holds it.

Release 4.4: one sphere for each name that holds something, built on Conforma 0.12.0. A name with two holders lies where
they cross (`fit_caps`) and a holder it does not lie in is followed by the stated edge; through 4.3 it was placed again
under each holder, and past some limits not at all. The same program of every fact of the 10 GiB, the same machine:

| | 4.3 | 4.4 |
|---|---:|---:|
| Spheres | 622,647 (copies counted) | 194,190 |
| Names in the lens of their holders | - | 1,797 |
| Holders followed by the stated edge | - | 33,455 |
| Names that found no place (answered by their stated edges) | - | 828 |
| Every sphere placed (`space`) | - | 23.6-24.0 s, 853 MiB at most |

| Question | 4.3 | 4.4 | Memory (4.4) |
|---|---:|---:|---:|
| `ask water` | 12.2 s | 7.4 s | 624 MiB at most |
| `ask dog` | 8.6 s | 6.2 s | 592 MiB at most |
| `ask Paris` | 8.8 s | 7.6 s | 583 MiB at most |
| `impact water` | 7.6 s | 5.2 s | 583 MiB at most |
| `path dog animal` | 4.2 s | 3.2 s | 583 MiB at most |
| `findings` | 162.5-181.6 s | 65.6 s | 745 MiB at most |

What follows is now whole: `ask water` gives 651 lines where 4.3 gave 343 (312 new, 4 gone), each new one through stated
facts (water found_in Africa: water found_in food, food located_in Korea, Korea located_in Asia, and on to Africa through
places the reader misread). `findings` gives 7,753 where 4.3 gave 8,602: 860 fewer "placed apart", whose two places share
another name (Asia and South Asia share 814), 3 more, and 8 more "denied, yet follows". With Conforma 0.12.0's first walk
(from the spheres nothing holds, 450 directions) placing every sphere took 118.1 s. The 828 names that found no place each
lie in a sphere that a larger sphere, placed later and crossing it, almost covers.

Release 4.4.1, built on Conforma 0.12.1: every name finds its place. Conforma's `fit_caps` puts a sphere where it crosses
no sphere past its centre (neither holds the centre of the other), so a sphere crossed by a larger one placed later keeps
room for what it holds. The same program, the same machine:

| | 4.4.0 | 4.4.1 |
|---|---:|---:|
| Spheres | 194,190 | 195,018 |
| Names that found no place | 828 | 0 |
| Names in the lens of their holders | 1,797 | 1,728 |
| Holders followed by the stated edge | 33,455 | 39,006 |
| Every sphere placed (`space`) | 23.6-24.0 s, 853 MiB at most | 19.2 s, 839 MiB at most |

| Question (one run each) | 4.4.0 | 4.4.1 | Memory (4.4.1) |
|---|---:|---:|---:|
| `ask water` | 7.4 s | 6.6 s | 620 MiB at most |
| `ask dog` | 6.2 s | 5.8 s | 592 MiB at most |
| `ask Paris` | 7.6 s | 6.6 s | 583 MiB at most |
| `impact water` | 5.2 s | 4.4 s | 583 MiB at most |
| `path dog animal` | 3.2 s | 3.2 s | 583 MiB at most |
| `findings` | 65.6 s | 62.0 s | 756 MiB at most |

The answers hold the same facts as 4.4.0's: `ask water`, `ask Paris`, `impact water`, `path dog animal` and every one of
the 7,753 findings are the same line for line, and `ask dog` gives the same lines in another order (what follows is listed
in the order of the spheres). The 828 names were answered through their stated edges before; now their spheres carry
them. More holders are followed by the stated edge (39,006 where 4.4.0 had 33,455): a sphere that may not cross another
past its centre fits in the lens of fewer of its holders.

Release 4.5.0, built on Conforma 0.13.0: no holder comes first. A name with one holder is proposed inside it; a name with
more has none first, and is proposed among them all, in the sphere of theirs it lies deepest in. A sphere leans toward the
nearest of the spheres it shares a member with. Conforma's `fit_caps` takes the spheres a name is to lie in as a set: it
puts the name where as many of them as can cross, the one left out first being the one that meets the fewest of the
rest, so which holders the name lies in is decided by where they lie, never by their order. Before, a name had to lie in
its first holder in alphabetical order (whale lay in "adult", of its 25 kinds). Nothing is counted and no holder is ranked
above another. The same program, the same machine, the two releases in turns:

| | 4.4.1 | 4.5.0 |
|---|---:|---:|
| Spheres | 195,018 | 195,018 |
| Names that found no place | 0 | 0 |
| Names in the lens of their holders | 1,728 | 4,131 |
| Holders followed by the stated edge | 39,006 | 32,905 |
| Every sphere placed (`space`) | 20.8 s, 849 MiB at most | 23.2 s, 901 MiB at most |

| Question (one run each) | 4.4.1 | 4.5.0 | Memory (4.5.0) |
|---|---:|---:|---:|
| `ask water` | 7.0 s | 7.4 s | 629 MiB at most |
| `ask dog` | 6.6 s | 6.6 s | 593 MiB at most |
| `ask Paris` | 7.6 s | 7.4 s | 583 MiB at most |
| `impact water` | 4.8 s | 4.8 s | 584 MiB at most |
| `path dog animal` | 3.4 s | 3.6 s | 583 MiB at most |
| `findings` | 67.3 s | 70.6 s | 759 MiB at most |

The answers hold the same facts as 4.4.1's: every fact line of `ask water`, `ask dog`, `ask Paris` and `path dog animal`,
every one of the 83,283 lines of `impact water --limit 100000` and every one of the 7,754 findings. What follows is
listed in the order of the spheres, so the lines come in another order, and the summary lines of `ask` (the first 20 of
what a name is, lies in, holds and crosses) and the first 50 of `impact` show others of the same facts. 6,101 more of
the holders (15.6%) are now carried by the space; the rest are followed by their stated edges, as before.

Release 4.6.0: no limit on a program's size. The option that held a file to a size (`--ratio N`, at most 1/N of the text
read) is gone, so no fact is ever let go to make a file smaller, and no offset is made coarser: a file holds every fact read,
each with the byte offset of its sentence, and is as small as those facts make it (1/668.7 of the text at 10 GiB, as
measured for 4.3: what is read and written is unchanged since). Memory's bound while reading (`--track-max`) is the only
reason a fact is let go; at 10 GiB it let none go. A file an earlier release held to a size is still read.

Release 4.7.0: the four fixes of the quality assessment, and the quality gate. The reader no longer turns a statement about
one thing ("the drug is a powerful muscle relaxant", "each cell", a relative clause) or a figure ("a vehicle to deliver",
"a melting pot") into a statement about a whole kind, nor "used as" into a kind; it reads lists after "like" and
"countless other", "Xs of the Z, including", a role before a name ("telegraph worker Joseph May") and names written with
particles, capitals or a possessive ("Cirque du Monde", "CMYK", "Lincoln's"). Places hold individuals only. Two dates of
one name in the same year, one written more fully, agree; two more than 125 years apart are "dates a lifetime apart", two
people of one name. Names that differ only in case are one name. The same 10 GiB of FineWeb-Edu, one run each:

| | 4.6.0 | 4.7.0 |
|---|---:|---:|
| Program | 16,057,321 bytes (1/668.7) | 18,425,716 bytes (1/582.7) |
| Facts | 1,576,916 | 1,831,210 |
| Names | 1,003,531 | 1,165,597 |
| Names that differ only in case from another | 10,636 | 28 |
| Ingest | 513.3 s (measured for 4.3) | 775.0 s, 849.7 MiB at most |
| Kinds on the is_a cycle | 1,610 | 1,513 |
| Names on the located_in cycle | 74 | 10 |
| Findings | 7,753 | 6,180 |
| of which "dates differ" | 3,220 | 1,320, and 283 "dates a lifetime apart" |

The 1 GiB, read today twice by each: 69.1-71.5 s for 4.6.0, 72.3-77.1 s for 4.7.0 (and 72.3-83.9 s for 4.7.0 without
names in any case): the machine was slower than when 4.3 was measured, and the two releases read at about one speed.
The 28 names left are capitals that are not ASCII ("BRONTË", "Brontë"): Conforma's `lower` folds ASCII only.

What follows changed most for kinds. `ask water` on 4.6.0 gave 621 lines of what follows; 503 of them are gone, all of
them a kind placed in a place ("water located_in consistency", "water found_in Alcohol Awareness Month"): of 50 drawn
at random, 11 are true only as water is found everywhere ("water found_in France") and 39 are false or mean nothing.
What follows by is_a is still mostly wrong, from figures the reader takes at their word ("treatment is a blunt weapon",
"molecules are lazy creatures") and the cycle of 1,513 kinds they make: of 40 drawn from what water is, 3 are right.

| Question (one run each, this machine today) | 4.6.0 | 4.7.0 | Memory (4.7.0) |
|---|---:|---:|---:|
| `ask water` | 9.4 s | 12.6 s | 836 MiB at most |
| `ask dog` | 7.4 s | 13.6 s | 768 MiB at most |
| `ask Paris` | 7.8 s | 10.6 s | 803 MiB at most |
| `impact water` | 5.6 s | 8.2 s | 717 MiB at most |
| `path dog animal` | 3.6 s | 5.2 s | 717 MiB at most |
| `findings` | 87.6 s | 90.9 s | 899 MiB at most |

A question costs more: the program holds 16% more facts and names, and every question still decodes the whole program
and builds its trees before it places the spheres it needs.

Release 4.8.0: the space stored with the program (format 3). A program is placed when it is written, and its space saved
in the file's `G` record; a question loads it and walks it. The page and `meaning serve` keep the program and its space
loaded between questions. Two costs every question paid are gone too: a question sorts only the facts of the names it
asks about (it sorted every fact), and code that read a tree's spheres no longer copies them (`findings` copied the whole
program's spheres for each denial it checked). The same 10 GiB program (4.7.0's facts, 1,831,210), one run each:

| | 4.7.0 | 4.8.0 |
|---|---:|---:|
| Program file | 18,425,716 bytes | 41,609,606 bytes (23,183,890 of them the space) |
| Writing it (`import` of the 4.7.0 file) | 21.6 s, 1,197 MiB at most | 68.4 s, 2,961 MiB at most |

| Question, a process each (this machine today) | 4.8.0, space stored | 4.8.0, 4.7.0's file (placed on demand) | Memory (stored) |
|---|---:|---:|---:|
| `ask water` | 7.0 s | 7.2 s | 1,588 MiB at most |
| `ask dog` | 7.2 s | 7.2 s | 1,588 MiB at most |
| `ask Paris` | 6.6 s | 6.6 s | 1,588 MiB at most |
| `impact water` | 7.2 s | 6.0 s | 1,588 MiB at most |
| `path dog animal` | 4.2 s | 3.8 s | 771 MiB at most |
| `findings` | 16.4 s | 20.8 s | 1,708 MiB at most |

(4.7.0 took 12.6, 13.6, 10.6, 8.2, 5.2 and 90.9 s for these on another day, in the table above.) A question in a process
of its own gains little from the stored space: it reads the whole space (about 4 s) where placing the part it names costs
about as much. The stored space pays when it stays loaded. `meaning serve`, the same program, one process:

| Question, in order | Time |
|---|---:|
| `ask water` (the program read and its space loaded) | 6.59 s |
| `ask water` | 0.59 s |
| `ask dog` | 0.50 s |
| `ask Paris` | 0.59 s |
| `impact water` | 0.64 s |
| `path dog animal` | 1.06 s |
| `findings` | 6.62 s |
| `ask water` | 0.46 s |
| `space water 20` (a space made for the name) | 5.44 s |

2,162 MiB at most. Every fact line of these answers is the one a process of its own gives. Against placing on demand,
`impact`, `path` and `findings` are the same lines, and `ask` gives every stated and following fact the same with no
limit (3,005 lines for water); its summary lines (the first 20 of what a name is, holds and crosses) can show others:
the order of the spheres, and which ones a sphere crosses, depend on what else is placed.

The page compiles a program of up to 1,048,576 facts. Its engine (`meaning.js` over the WebAssembly module, under Node),
fed FineWeb-Edu a mebibyte at a time:

| Text | Facts | Program | Time | Memory |
|---|---:|---:|---:|---:|
| 5,659,429,277 bytes | 1,025,364 | 23,685,753 bytes, with its space | 481.8 s (about 23 s to place and write) | 1,359 MiB after it |
| 5,970,175,135 bytes | 1,076,244 (past the bound) | 11,002,429 bytes, no space | 495.5 s | 955 MiB after it |

Reading took 1.3 s for every 16 MiB from the first to the last. WebAssembly memory never shrinks, so the memory after is
about the most the page reached; its limit is 2 GiB. On the compiled program the first question (`ask water`) took 3.6 s
and the next (`ask dog`) 0.3 s. Not verified: a page in a browser tab at these sizes, and 50 GB.

Release 4.10.0, built on Conforma 1.1.0: the page on the browser's WebGPU. With `?math=gpu` (or `qpu`), in a browser
that has WebGPU, the engine's kernels run on the browser's GPU; WGSL has no 64-bit float, so Conforma works out each
double `+`, `-`, `*` and `/` exactly on 32-bit integers, and the digits are the CPU's. Every call of `meaning.js` then
gives a Promise (`meaning.gpu` is `true`), and the page awaits each. In Chromium's headless shell on its software GPU
(SwiftShader), the page with `?math=gpu` named its level `gpu (WebGPU: google swiftshader)`, checked itself, and `ask`
gave the CPU's answer character for character. Not verified: a hardware GPU, and the time against the CPU.

## Quality

Release 8.5.0 on the three sets. 8.4.0 is scored on the same sentences, with the facts judged for 8.5.0 listed, so that both are scored the
same way:

| Set | Sentences | Precision 8.5.0 | Precision 8.4.0 | Recall 8.5.0 | Recall 8.4.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 70.8% (340 of 480) | 69.5% (338 of 486) | 74.2% (112 of 151) | 71.5% (108 of 151) |
| In whole documents of 449 to 641 KB | 117 | 69.1% (208 of 301) | 67.5% (204 of 302) | 63.5% (47 of 74) | 62.2% (46 of 74) |
| Development | 740 | 59.2% (1,584 of 2,674) | 57.1% (1,559 of 2,730) | 81.9% (596 of 728) | 79.7% (580 of 728) |

- **From facts to sentences and back:** 35 sentence patterns state known facts by how they are made ("Farmers need foods such as {as}, {bs},
  and {cs}."). Filled with the 8,180 common nouns and 2,501 verbs of WordNet, 8.5.0 finds 96.5% of the 296,294 facts they state and 8.4.0 87.1%;
  99.5% and 88.7% of the facts read are stated. The table is in every release's report. 12 of the patterns are new and are the kinds of
  sentence 8.5.0's rules were written for, so this says that those kinds are read whatever the word, not how good the reader is on real text.

  | Pattern | 8.5.0 | 8.4.0 |
  |---|---:|---:|
  | "but not" ("applies to bread but not to milk") and "not ... but" | 98.0 and 97.7% | 49.3 and 49.2% |
  | a role without an article ("John Brown was director of the fund") | 97.4% | 48.7% |
  | "in honor of" | 97.1% | 46.7% |
  | an adverb and a participle ("newly made tiles") | 97.2% | 0% |
  | "according to": of the facts read, those stated | 100% | 50.0% |
  | a verb and a list of three | 89.1% | 90.6% |
  | a list of verbs | 94.3% | 95.0% |
  | the other 27, and "according to" | 93.7 to 98.4% | 93.6 to 98.4% |

  The two that fell are the price of a rule: some 200 nouns the dictionary lists as verbs too are read as nouns ("wireless phones pose
  risks" is no one who phones), so "farmers finger tiles, ..." and 37 more verbs of the backtest are not read where they stand bare in a list.
- **On web text:** of 400 documents that neither release had seen (1.8 MB, from four places far into sample-10BT), 1,610 facts are 8.5.0's alone and
  2,361 8.4.0's alone, by the names they join, of some 42,000. Of 60 drawn at random from each, mixed and judged beside their sentences without
  knowing whose they were, the sentence states 33 of 8.5.0's and 9 of 8.4.0's (a build before its last two rules, on participles with an
  adverb and on who said what).

Release 8.4.0 on the three sets; it reads as 8.3.0 does, and scores the same.

Release 8.3.0 on the three sets. 8.2.0's precision is counted with the facts judged for 8.3.0 listed, so that both are scored the same
way:

| Set | Sentences | Precision 8.3.0 | Precision 8.2.0 | Recall 8.3.0 | Recall 8.2.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 69.3% (337 of 486) | 68.2% (331 of 485) | 71.5% (108 of 151) | 70.9% (107 of 151) |
| In whole documents of 449 to 641 KB | 117 | 67.5% (204 of 302) | 67.4% (205 of 304) | 62.2% (46 of 74) | 62.2% (46 of 74) |
| Development | 580 | 52.8% (1,188 of 2,249) | 52.1% (1,164 of 2,234) | 83.7% (463 of 553) | 82.3% (455 of 553) |

- **From facts to sentences and back:** 23 sentence patterns state known facts by how they are made ("Farmers need foods such as {as}, {bs},
  and {cs}."). Filled with the 8,180 common nouns and 2,501 verbs of WordNet, 8.3.0 finds 96.1% of the 183,363 facts they state and 8.2.0 61.9%;
  99.4% and 81.5% of the facts read are stated. The table is in every release's report. The patterns are the kinds of sentence 8.3.0's rules
  were written for, so this says that those kinds are read whatever the word, not how good the reader is on real text.

  | Pattern | 8.3.0 | 8.2.0 |
  |---|---:|---:|
  | "for example", "e.g." and "especially" | 96.5 to 98.3% | 0% |
  | a noun before a noun ("make glass bottles") | 98.4% | 0% |
  | an item with a phrase or a participle ("bread, tiles made in Rome, and milk") | 95.4 and 94.7% | 46.7 and 47.7% |
  | "not" before an item ("bread, not cheese") | 97.7% | 47.6% |
  | "like" before a list, of a subject | 96.9% | 32.0% |
  | a verb and a list of three | 90.6% | 85.7% |
  | the other 13 | 93.6 to 97.7% | 90.6 to 95.8% |

- **On web text:** of the 2 MB, 1,662 facts are 8.3.0's alone and 1,747 8.2.0's alone, by the names they join. Of 40 drawn at random from each,
  mixed and judged beside their sentences without knowing whose they were, the sentence states 21 of 8.3.0's and 12 of 8.2.0's.

Release 8.2.0 on the three sets:

| Set | Sentences | Precision 8.2.0 | Precision 8.1.0 | Recall 8.2.0 | Recall 8.1.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 68.2% (331 of 485) | 64.0% (350 of 547) | 70.9% (107 of 151) | 71.5% (108 of 151) |
| In whole documents of 449 to 641 KB | 117 | 67.4% (205 of 304) | 66.6% (213 of 320) | 62.2% (46 of 74) | 62.2% (46 of 74) |
| Development | 580 | 51.8% (1,158 of 2,234) | 49.5% (1,197 of 2,417) | 82.3% (455 of 553) | 82.3% (455 of 553) |

Release 8.1.0 on the two sets; it reads as 8.0.0 does, and scores the same:

| Set | Sentences | Precision | Recall |
|---|---:|---:|---:|
| Held out | 150 | 64.0% (350 of 547) | 71.5% (108 of 151) |
| Development | 580 | 49.5% (1,197 of 2,417) | 82.3% (455 of 553) |

Release 8.0.0 on the two sets; it reads as 7.6.0 does, and scores the same:

| Set | Sentences | Precision | Recall |
|---|---:|---:|---:|
| Held out | 150 | 64.0% (350 of 547) | 71.5% (108 of 151) |
| Development | 580 | 49.5% (1,197 of 2,417) | 82.3% (455 of 553) |

Release 7.6.0 on the two sets. 7.5.0's precision is counted with the facts judged for 7.6.0 listed, so that both are scored the same way:

| Set | Sentences | Precision 7.6.0 | Precision 7.5.0 | Recall 7.6.0 | Recall 7.5.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 64.0% (350 of 547) | 63.8% (335 of 525) | 71.5% (108 of 151) | 70.2% (106 of 151) |
| Development | 580 | 49.5% (1,197 of 2,417) | 48.1% (1,107 of 2,301) | 82.3% (455 of 553) | 82.3% (455 of 553) |

- **What followed in 7.6.0** took the facts of all texts together: of 90 drawn at random from the 10.7 MB, 45 that one text says and 45
  that take several, 25 and 8 were right, and of 24,508 of its things that followed in 1,184 of the texts 1,119 were of the first sort.

Release 7.5.0 on the two sets; it reads as 7.4.0 does, and scores the same:

| Set | Sentences | Precision | Recall |
|---|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 70.2% (106 of 151) |
| Development | 580 | 47.8% (1,101 of 2,301) | 82.3% (455 of 553) |

Release 7.4.0 on the two sets, scored the same way as 7.3.0:

| Set | Sentences | Precision 7.4.0 | Precision 7.3.0 | Recall 7.4.0 | Recall 7.3.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.8% (335 of 525) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.8% (1,101 of 2,301) | 47.9% (1,102 of 2,302) | 82.3% (455 of 553) | 82.3% (455 of 553) |

Release 7.3.0 on the two sets, scored the same way as 7.2.0:

| Set | Sentences | Precision 7.3.0 | Precision 7.2.0 | Recall 7.3.0 | Recall 7.2.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.8% (335 of 525) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.9% (1,102 of 2,302) | 47.9% (1,102 of 2,302) | 82.3% (455 of 553) | 82.3% (455 of 553) |

- **The facts read are the same,** and so is what answers them. Of 1,389 questions on the two texts above, each asked of the whole program
  in the space and of the part it needs, all have the same answer both ways. Against 7.2.0, the 1,062 `find` answers and the
  `findings` are the same; where several
  things are equally near or several paths equally short, `ask`, `impact` and `path` may name another of them first, or cut a long list
  elsewhere, as the order now comes from the program and not from where things were placed.

Releases 7.2.0 and 7.1.0 on the same two sets, as they stood in 7.2.0, scored the same way:

| Set | Sentences | Precision 7.2.0 | Precision 7.1.0 | Recall 7.2.0 | Recall 7.1.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.8% (335 of 525) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.9% (1,102 of 2,302) | 47.9% (1,102 of 2,302) | 82.3% (455 of 553) | 82.3% (455 of 553) |

- **The facts read are the same;** what changes is where the kinds of link lie, one sphere for each stem, and so what one lookup finds.
  Of 104 questions drawn at random on 11,784,340 bytes of FineWeb-Edu, `ask`, `find` and `path` lost no line of 7.1.0's answers and
  9 gained some; `impact` reaches the same names at the same number of steps (10 names, without a limit), in another order.
  `findings` says the same 280 lines.

Releases 7.1.0 and 7.0.0 on the same two sets, as they stood in 7.1.0, scored the same way:

| Set | Sentences | Precision 7.1.0 | Precision 7.0.0 | Recall 7.1.0 | Recall 7.0.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.8% (335 of 525) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.9% (1,102 of 2,302) | 47.8% (1,101 of 2,301) | 82.3% (455 of 553) | 82.3% (455 of 553) |

- **Nearly the same facts are read;** the one more on the development set is a fact read twice, so no gain. What changes is that
  what is only supposed or asked is marked as such, and that a question finds what a noun made of its word says.

Releases 7.0.0 and 6.10.0 on the same two sets, as they stood in 7.0.0, scored the same way:

| Set | Sentences | Precision 7.0.0 | Precision 6.10.0 | Recall 7.0.0 | Recall 6.10.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.8% (335 of 525) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.8% (1,101 of 2,301) | 47.8% (1,101 of 2,301) | 82.3% (455 of 553) | 82.3% (455 of 553) |

- **The facts read are the same;** what changes is where they lie and how a question finds them. The answers of thirteen
  questions on the program of 10.7 MB were compared line by line: `ask`, `impact` and `findings` say the same, but for the
  wording shown where several say one thing, one more name found under a kind twice, and one false "dates differ" gone (one
  date given twice by one sentence); one `path` of two takes another way as short.

Releases 6.10.0 and 6.9.0 on the same two sets, as they stood in 6.10.0, scored the same way:

| Set | Sentences | Precision 6.10.0 | Precision 6.9.0 | Recall 6.10.0 | Recall 6.9.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.8% (335 of 525) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.8% (1,101 of 2,301) | 47.8% (1,099 of 2,298) | 82.3% (455 of 553) | 82.1% (454 of 553) |

- **What the reader reads differently:** a passive denied by "not" keeps its verb ("cholera is not caused by bacteria", where 6.9.0
  read "is not by bacteria"), and a verb's base form after a doubled letter or a dropped "e" follows English spelling: "hoped" is
  "hope", "rated" "rate", where 6.9.0 took "hop" and "rat". The rest of what changed is in the answers.
- **One doing, whichever way it is said:** on the program of 10.7 MB `findings` gives 35 contradictions where 6.9.0 gave 12, all 12
  among them. The 23 new ones were read against their sentences: 3 are two statements about the same thing that do oppose each
  other (does homogenization give milk its soft curd, may jurors ask questions, does a vote make a difference). In the other 20
  one general word stands for different ones: the people who have diabetes and the people who don't, the government of one
  country and of another. `impact virus 1` gives 258 lines where 6.9.0 gave 225, `impact vaccine 1` 118 where it gave 93; none is lost.
- **What a thing is:** 40 of 45 answers of `ask`'s `is` line, drawn at random from the 10.7 MB, are right (measured with 6.9.0).
- **What follows is still mostly wrong on web text:** of 24 answers with one statement on the way 5 are right, of 24 with two 3.
  A word means one thing in one text and another in the next, and a fact is one author's. So `ask` gives them apart from what
  is said, each by way of what. In a text that uses its words in one sense ("Poodles are dogs. Dogs are mammals.") they hold.
- **What the precisions say:** on the held-out set each fact read was judged against its sentence, but for a few that 6.7.0's
  last rules added and that count as wrong. On the development set a fact that no line lists counts as wrong, right or not,
  so the reader is better than that number.
- **What is missed:** 45 of the 151 required facts. Of the 98 missed on the development set about a third are items of long
  lists, whose commas can be linked in many ways that cost as little, and about a third are read under a longer or a shorter name.

Releases 6.9.0 and 6.8.0 on the same two sets, as they stood in 6.9.0, scored the same way:

| Set | Sentences | Precision 6.9.0 | Precision 6.8.0 | Recall 6.9.0 | Recall 6.8.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.8% (335 of 525) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.8% (1,099 of 2,298) | 47.7% (1,099 of 2,302) | 82.1% (454 of 553) | 82.1% (454 of 553) |

- **The facts read are the same;** what changes is what a program concludes from them.
- **What a thing is:** of the program of 10.7 MB, 45 answers of `ask`'s `is` line were drawn at random by the rules of each
  release, mixed, and judged one by one: with 6.8.0's 9 of 45 are right, with 6.9.0's 40 of 45. 73,949 names have such an
  answer, where 13,007 had: most by what their own name says.
- **What follows is still mostly wrong on web text:** of 24 answers with one statement on the way 5 are right, of 24 with two 3.
  A word means one thing in one text and another in the next, and a fact is one author's. So `ask` gives them apart from what
  is said, each by way of what. In a text that uses its words in one sense ("Poodles are dogs. Dogs are mammals.") they hold.
- **What the precisions say:** on the held-out set each fact read was judged against its sentence, but for a few that 6.7.0's
  last rules added and that count as wrong. On the development set a fact that no line lists counts as wrong, right or not,
  so the reader is better than that number.
- **What is missed:** 45 of the 151 required facts. Of the 99 missed on the development set about a third are items of long
  lists, whose commas can be linked in many ways that cost as little, and about a third are read under a longer or a shorter name.

Releases 6.8.0 and 6.7.0 on the same two sets, as they stood in 6.8.0, scored the same way:

| Set | Sentences | Precision 6.8.0 | Precision 6.7.0 | Recall 6.8.0 | Recall 6.7.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 63.8% (335 of 525) | 63.7% (334 of 524) | 70.2% (106 of 151) | 70.2% (106 of 151) |
| Development | 580 | 47.7% (1,099 of 2,302) | 47.7% (1,098 of 2,300) | 82.1% (454 of 553) | 82.1% (454 of 553) |

- **What 6.8.0 reads that 6.7.0 did not:**
  - who does what a clause without a subject says: "The village fights drought by creating artificial glaciers", "After forcing
    the army from the north, the separatists seized Timbuktu"; and nobody where the clause need not have come about ("died
    before reaching Rome") or says what is done to a thing ("By mixing solvents, results can be improved");
  - denials: "no longer", "by no means", "in no way", "none of", "without causing", "not a fish but a mammal". 6.7.0 read
    "The company no longer sells cars" as selling cars;
  - a dash closes only what one of its own kind opens: 6.7.0 took "-" and "–" for a pair, and could cut a letter in two.
- **How much that is:** little. On 1,743 other sentences 6.8.0 reads 6,226 different facts, 18 more than 6.7.0, and loses none.
  It says who does what more often, and is right about what is denied; it does not find more of the required facts.
- **The sets changed by one sentence:** S071 of the held-out set showed that "no longer" was not read, so it was moved to the
  development set, and S150 drawn at random and annotated before any reader read it. For that alone the baseline's
  held-out precision goes from 0.639 to 0.638 and its development recall from 0.822 to 0.820 (6.7.0 has 0.637 and 0.820 on the
  same sentences); held-out recall goes from 0.700 to 0.701.
- **What the precisions say:** on the held-out set each fact read was judged against its sentence, but for a few that 6.7.0's
  last rules added and that count as wrong. On the development set a fact that no line lists counts as wrong, right or not,
  so the reader is better than that number.
- **What is missed:** 45 of the 151 required facts. Of the 99 missed on the development set about a third are items of long
  lists, whose commas can be linked in many ways that cost as little, and about a third are read under a longer or a shorter name.

Releases 6.7.0 and 6.6.0 on the same two sets, as they stood in 6.7.0, scored the same way:

| Set | Sentences | Precision 6.7.0 | Precision 6.6.0 | Recall 6.7.0 | Recall 6.6.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 64.0% (332 of 519) | 68.6% (297 of 433) | 70.0% (105 of 150) | 64.0% (96 of 150) |
| Development | 579 | 47.7% (1,095 of 2,295) | 46.8% (947 of 2,023) | 82.2% (453 of 551) | 80.2% (442 of 551) |

- **Held out:** 6.7.0 reads 86 more facts, 35 of them right, and finds 9 more of the 150 required: 12 found that 6.6.0 missed,
  3 lost (one each in S045, S074 and S140). So it finds more, and a smaller share of what it reads is right: the baseline's held-out
  precision is lowered from 0.683 to 0.639, and the other three are raised.
- **Which sentences got worse, and why:** 26 of the 150 give more wrong facts than before, S140 11 more, S081 4, S103, S101 and
  S032 3 each, the rest 1 or 2. Most are of one kind: what a preposition after a noun says of it, as in "the office in Berlin"
  (link types `M J`). 6.6.0 left out "to", "from", "at", "with", "by" and the prepositions of time there; 6.7.0 takes the
  noun wherever the reading links it. On this set 14 more of these facts are right and 14 more wrong. Leaving out those with
  "to", "into", "from", "at" and of time was tried: of 30 facts it dropped on other sentences about half were right, so it was not kept.
- **What the precisions say:** on the held-out set each fact read was judged against its sentence, but for 3 that the last
  rules added and that count as wrong. On the development set a fact that no line lists counts as wrong, right or not, so the reader
  is better than that number.
- **The held-out sentences were seen:** those facts were judged, with their sentences, before the rule for what a comma adds was
  written. That rule was written and chosen on the development set and on other sentences, and it found none of the 9.
- **What 6.7.0 reads that 6.6.0 did not:**
  - of readings that cost the same, those with the shortest links, so that fewer facts are lost to a disagreement;
  - what brackets or a pair of dashes hold, and each item of a list, as sentences of their own; names in quotation marks;
  - who does what a comma adds: "Music can change the nature of routine tasks, facilitating new connections";
  - "neither ... nor", "elected Anna president", "taller than", "it was ... that", and words the dictionary does not list.
- **What is missed:** 45 of the 150 required facts; among them those of sentences that are not grammatical, and those the
  readings that are still equal do not agree on. "No longer" does not yet deny a fact.

Releases 6.6.0 and 6.5.0 on the same two sets, as they stood in 6.6.0, scored the same way:

| Set | Sentences | Precision 6.6.0 | Precision 6.5.0 | Recall 6.6.0 | Recall 6.5.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 68.4% (296 of 433) | 68.4% (290 of 424) | 64.0% (96 of 150) | 64.0% (96 of 150) |
| Development | 579 | 45.2% (914 of 2,023) | 44.4% (878 of 1,978) | 80.2% (442 of 551) | 79.9% (440 of 551) |

- **Held out:** neither release was written with these sentences. Both find the same 96 of the 150 facts required, and one
  fact read in three is wrong. 6.6.0 reads 9 more facts here, 6 of them right, and leaves none out. So it reads a little more,
  as often right, and finds no more of what this set requires.
- **What the precisions say:** on the held-out set each fact read was judged against its sentence. On the development set a
  fact that no line lists counts as wrong, right or not, so the reader is better than that number. The facts that only one
  of the two readers gave and no line listed were judged, shuffled and without the reader's name: the 33 of the development
  set that its sentences state are listed as acceptable; of the held-out set's none was.
- **What 6.6.0 reads that 6.5.0 did not:**
  - of what a preposition right after a noun says something: "a layer of ash in Mongolia" says that the ash is there. "To",
    "from", "at", "with", "by" and the prepositions of time are left out of this, as they mostly belong to what is done;
  - of what a clause after "that", "which" or "who" says something, the nearest noun: "a week of exercise that causes rapid
    breathing";
  - "was" before an "-ing" as its verb: "California was constructing homes".
- **What is missed:** sentences that are not grammatical, and what no linkage of a sentence says for sure: of several readings
  that cost the same, only the facts all of them agree on are kept.

Release 6.0.0 reads by link grammar. Both readers below read the same two sets, as they stood in that release, and were
scored the same way:

| Set | Sentences | Precision 6.0.0 | The rules of 5.3.0 | Recall 6.0.0 | The rules of 5.3.0 |
|---|---:|---:|---:|---:|---:|
| Development | 379 | 30.2% (417 of 1,379) | 32.8% (405 of 1,234) | 75.3% (275 of 365) | 67.1% (245 of 365) |
| Held out | 100 | 67.5% (139 of 206) | 68.4% (141 of 206) | 42.6% (43 of 101) | 42.6% (43 of 101) |

- **On sentences neither has seen, the two read about as well:** 43 of the 101 facts required, and one fact read in three
  is wrong. Link grammar reads what a dictionary people wrote defines, and its kinds are link types rather than the engine's
  own relations; it does not yet find more of what ordinary sentences state.
- **Held out:** a new set. The reader was written with the one before, whose 100 sentences are now in the development set;
  the new 100 were drawn at random and annotated before any reader saw them. It asks for 101 facts where the old one asked
  for 28, so its recall is not to be compared with that of releases before (71.4%), and the baseline's is lowered to it.
  Its precision is a judgment: the 270 facts the two readers gave that no line listed were judged one by one, without
  knowing which reader gave them; 143 are stated and were added as acceptable, 127 are not.
- **Development:** its gold lists only some of what a sentence states, so every other fact read counts as wrong. Its
  recall is what the sentences the reader was written with give, not what others will.

| Set | Sentences | Precision 4.6.0 | Precision 4.7.0 | Recall 4.6.0 | Recall 4.7.0 |
|---|---:|---:|---:|---:|---:|
| Development (sentences with a fact, chosen to annotate) | 279 | 82.0% (277 of 338) | 85.6% (297 of 347) | 70.6% (238 of 337) | 76.0% (256 of 337) |
| Held out (100 drawn at random, annotated blind) | 100 | 0 of 2 | 14.3% (1 of 7) | 0 of 28 | 3.6% (1 of 28) |

The development set was used to make the fixes; the held-out set was not, and its recall shows how little of what
ordinary sentences state the reader finds. On it, 4.7.0 reads one wrong list ("various other islands" after a list of
countries gives five countries as islands, 5 of its 6 wrong facts), left as it is: the set is not fixed against.

Release 5.0.0 reads with the grammar, and its scores compare the two names a fact joins (and whether it is denied), as its
kinds are the grammar's words and not the old relations the gold sets were written in:

| Set | Sentences | Precision 5.0.0 | Recall 5.0.0 |
|---|---:|---:|---:|
| Development | 279 | 15.7% (153 of 976) | 39.5% (133 of 337) |
| Held out | 100 | 75.9% (198 of 261) | 39.3% (11 of 28) |

- **Held out:** 11 of the 28 facts annotated before any reader saw the sentences are found, where 4.7.0 to 4.10.0 found 1.
  Its precision is a judgment: each of the 261 facts 5.0.0 read was judged against its sentence, and the 198 it states were
  added to the set as acceptable (`~`). The 63 judged wrong are mostly parses the grammar gets wrong (a word taken for a
  noun, "Wake" cut from "Wake Forest Universities") and lists read past their end.
- **Development:** its gold lists only facts of the old reader's relations, and that reader was tuned on these sentences;
  every other fact the grammar joins counts as wrong. Of the 200 required facts not found, 57 join the same names but for a
  modifier the reader leaves out of a kind's name ("hybrid seed" read as "seed", "solid waste" as "waste"), 110 share one
  of their two names with a fact read, and 33 share neither.

Release 5.3.0 reads by the English definitions and the dictionary's word classes:

| Set | Sentences | Precision 5.3.0 | Recall 5.3.0 |
|---|---:|---:|---:|
| Development | 279 | 23.9% (240 of 1,004) | 59.9% (202 of 337) |
| Held out | 100 | 60.9% (140 of 230) | 71.4% (20 of 28) |

- **Held out:** 20 of the 28 facts annotated before any reader saw the sentences are found, where 5.0.0 to 5.2.0 found 11.
  Its precision fell from 75.9% to 60.9%: of the 147 facts 5.3.0 read that no line listed, 57 were judged stated and added as
  acceptable, and 90 not (`tests/quality/README.md`). They are idioms read as facts ("in terms of" gives "term of ..."), names
  cut short ("Joseph" for "Joseph May"), and misreadings ("power switch be tool"). The baseline's held-out precision is
  lowered to 0.608 for them; the other three numbers are raised.
- **Checks:** all 22 pass. Six were rewritten for the new reader, which gives the verb's base form and keeps a name whole:
  `including` ("major religion include Islam"), `role-before-names` ("Rick Mastracchio be astronaut", where the old one put
  the kind inside the person), `one-case` ("Berlin have commercial airport"), `whole-name` ("social circus program be
  created by Cirque du Soleil"), `title-before-names` ("Brett Kavanaugh write separate dissent") and `capitals-first`
  ("EADIS will use virtual work environment").
