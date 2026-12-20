# Instructions from the project's owner (verbatim; they take precedence over any summary or earlier design)

- "drive substantially higher compression in `.synprog` … especially for `synaptic-compact` on low-repetition corpora"
- "Use docker build"
- "Do not load document into memory. There should be incremental streaming mechanism to ingest and capsulise data."
- "it should be async incremental streaming and incremental ingestion … synprog supposed to be more compresed not less"
- "Keep js and wasm wrappers tiny and tight and delegate to c++ layer with optimised parallelized vector actor agents running on optimised parallelized fused kernels"
- "I presume we use qpu ecga exponential expansion compression"
- "We got it wrong. I want only .synprog and to be in form of qpu circuits."
- "THE PROGRAM MUST BE PRE-COMPILED AND STORED, SO IT IS JUST LOAD AND RUN."
- "No mutex no locks. Only spin-wait and compare-exchange."
- "Given the uploads is going to become larger and larger even 50gb any optimisation is welcomed"
- "This is a blocker and this is not acceptable. Work on it in a way to use exponential expansion compression and incremental without limits."
- "Can we move away from json"
- "I WANT YOU TO WORK ON COMPRESSION OF 1/1000 SO 50 GB OF SOURCE BECOME 50MB OF MEANING. DO NOT ASK ME A QUESTIONS AND WORK UNTIL YOU COMPLETE THE WORK!!!!!!"
- "Remove .syn and .synprog and local conforma and local fused kernels in svr-net/meaning and replace with svr-net/conforma implementation of programming language"
- "Make budget adaptive and the smallest possible which guarantee optimum meaning extraction"
- "Can we make kind links generic and try to delegate to conforma"
- "conforma  should  build graph on grade level router channels in hnsw already"

The specification these add up to, as confirmed with the owner:

1. One output: the store holds only program files, one per branch (`<branch>.meaning`), in Conforma's own binary format (packed records, CRC-32, DEFLATE, SHA-256). The engine is a Conforma program (svr-net/conforma, the `conforma/` submodule) compiled ahead of time, so a program just loads and runs. No `.syn`, no `.synprog`, no local conformal geometry and no local fused kernels: Conforma's spaces, kernels and runtime are used instead (the last instruction above, which replaced the `.synprog` and QPU-circuit form of this item).
2. No text in any form: no words, no word codes, no sentence hashes, no wording hashes. Only entities' names. Provenance is the source's SHA-1 plus where in it.
3. Meaning is at most 1/1000 of the source: 50 GB of source -> at most 50 MB of meaning, through exponential expansion compression (small circuits stored, expanded to the knowledge when run). The budget adapts (the instruction "Make budget adaptive ..."): the file is the smallest that holds every fact read, never more than 1/1000; when not every fact fits, the facts that carry the most meaning for their bytes are kept first, and the facts held in memory while reading follow the budget.
4. Incremental without limits, in bounded memory.

Working rules:
- The specification comes before keeping existing behaviour or existing tests. Behaviour that conflicts with it is removed and rebuilt; tests that lock in the old behaviour are rewritten to test the specification (never skipped), and each one changed is listed.
- Report only measured results; say "not verified" for anything not measured. Never claim something about the store without checking it.
- Do not ask the owner questions while doing this work; state decisions and their reasons instead.
- Build and test only through the Dockerfile and docker.
