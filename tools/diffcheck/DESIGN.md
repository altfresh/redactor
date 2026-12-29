# diffcheck — differential behaviour review (Job 2)

Given two revisions of a C/C++ file and a changed function, decide for that function:
- **PROVEN SAME** — never wrong. Only from a real proof:
  (a) exhaustive enumeration over the full input domain (small types),
  (b) identical normalised `-O2` assembly of old vs new,
  (c) Z3 UNSAT over a faithful SMT model (straight-line / bounded integer code).
- **DIFFERS** — a concrete minimised input with *both* outputs.
- **UNDECIDED** — no diff found but not proven; report effort (inputs tried, coverage).

## Target class (v1)
Free or namespaced functions whose parameters are in
{integer types, bool, float/double, `std::string_view`, `(const char*, size_t)`, `std::string`}
and whose return is in {integer, bool, `std::string`, `Rune`/`U32`, `std::vector<std::pair<size_t,size_t>>`}.
Pure (no global state) — enforced by compiling old/new in separate namespaces.

## Pipeline
1. `prep.py REV FILE` → emits a self-contained copy of FILE at REV with its `#include`s
   hoisted to the top (deduped, outside any namespace) and the body left to be namespace-wrapped.
2. `synth.py SPEC` → emits `harness.cpp`:
   - hoisted includes + shared Types once;
   - `namespace Old { <old body> }`  `namespace New { <new body> }`;
   - a type-directed `Reader` (bytes→args), calls `Old::f`/`New::f`, compares (`typedgen.hpp`);
   - entry points: libFuzzer (`LLVMFuzzerTestOneInput`) + standalone random/exhaustive `main`.
3. `run.py` orchestrates per function:
   - compile harness (old+new) with clang `-fsanitize=fuzzer` and a plain g++ build;
   - **DIFFERS:** libFuzzer + typed random + boundary corpus; minimise; capture both outputs;
   - **PROVEN SAME:** exhaustive for ≤2^24 domains; else identical-`-O2`-asm check; else Z3;
   - **UNDECIDED** otherwise, with effort stats.
4. `review.py COMMIT` — list changed functions, run each, fold proven-same, emit report JSON + HTML.

## Invariant (the crown jewel)
A wrong PROVEN-SAME is a hard failure. Every PROVEN path is itself re-attacked by long
independent fuzzing before it is trusted. The hidden benchmark scores: wrong-proven (==0 required),
decided share, seconds/function, counterexamples found vs false alarms.
