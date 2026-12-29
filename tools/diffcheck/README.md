# diffcheck — differential behaviour review

For a change (commit or PR range), diffcheck compiles the **old** and **new**
version of each changed function, runs both on thousands of generated inputs,
and reports each real behaviour difference with a replayable input — folding
away everything it can prove unchanged. Every function gets one of:

- **DIFFERS** — with a concrete input and both outputs.
- **PROVEN SAME** — from a real proof only: exhaustive enumeration of a small
  input domain, identical optimised machine code (following the whole
  call-and-data graph), or an SMT proof over straight-line integer code. Never
  from "fuzzed a while and saw nothing."
- **UNDECIDED** — honest, with the effort spent.

It never reports a wrong "proven same" and it never invents a difference.

## Run it locally

```sh
python3 tools/diffcheck/review.py . <COMMIT> \
    --libclang /usr/lib/llvm-18/lib/libclang.so.1 \
    --out review.json --html review.html
python3 tools/diffcheck/ci_report.py review.json      # Markdown summary
```

`<COMMIT>` is reviewed against its parent (`<COMMIT>^..<COMMIT>`). To review a
whole PR range, pass a commit with the head's tree and the base as parent:
`git commit-tree <head>^{tree} -p <base> -m range`.

## How far it reaches

- **Pure functions** over simple types — fuzzing, exhaustive enumeration, SMT,
  and machine-code-equality proofs.
- **Stateful methods** — the object is driven as a state machine: construct old
  and new, apply the same fuzzed sequence of calls, compare the return and every
  getter after each step (catches bugs that only appear after a call history).
- **Dependency-heavy classes** (two-process engine) — each side is built as its
  own program against the project's real libraries (e.g. the QuickJS-backed
  search core) and compared on the same coverage-guided inputs. Reached as a
  fallback when the single-translation-unit build can't link; reports honestly
  ("needs SDL", etc.) when a class can't be built headless.

## Dependencies

`g++`, `clang-18` + `libclang-rt-18-dev` (libFuzzer), `z3`, and the Python
packages `z3-solver`, `libclang`, `tree-sitter-cpp`. The CI workflow
(`.github/workflows/diffcheck.yml`) installs these.

## Layout

| file | role |
|---|---|
| `review.py` | entry point: find changed functions, build specs, fold the report |
| `prep.py` / `synth.py` | extract each revision's source; generate the differential harness |
| `run.py` | orchestrate one function: build, exhaustive/fuzz, then prove |
| `prove.py` | sound equivalence proofs (asm-equality, SMT) |
| `twoproc.py` | two-process engine + automatic dependency discovery |
| `typedgen.hpp` | typed input decoder and output comparison used by the harness |
| `ci_report.py` | render a review as Markdown for a PR comment / job summary |
