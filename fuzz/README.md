# Fuzzing

libFuzzer targets with AddressSanitizer and UndefinedBehaviorSanitizer, for
the code that reads untrusted bytes. The whole core is instrumented, so a
bug anywhere a target reaches is caught, not only in the target's own file.

| Target | What it reads | Oracle besides crashes and sanitizer reports |
|---|---|---|
| `fuzz_server` | `redactor --serve` JSON-RPC text frames and binary frames, against a real workspace on disk | Nothing outside the workspace changes, and no answer holds the secret file planted outside it. The fixture has symlinks a repository could contain: a directory link out, a file link to the secret, a dangling link, a relative link that climbs out, and a sibling folder whose name starts like the workspace. Methods that start processes (`git.*`, `lsp.*`, `dap.*`, `term.*`) are skipped. |
| `fuzz_vt` | Bytes a program writes to the terminal (escape sequences, UTF-8), in two writes with a resize between them | — |
| `fuzz_csv` | CSV/TSV rows, the clipboard paste parser, delimiter detection | Cell offsets stay inside the row; quoting a parsed value and parsing it again gives the value back. |
| `fuzz_query_origin` | The `?token=` query parameter and the Origin allowlist | A value returned for `token` is a `token=` pair of the query; with no list, an allowed origin's host is exactly `127.0.0.1`, `localhost` or `[::1]`. |

## Build

A build directory of its own, with clang:

```bash
CC=clang CXX=clang++ cmake -B build-fuzz -DREDACTOR_FUZZ=ON -DSDL_OPENGLES=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-fuzz --target fuzz_all
```

## Run

Give each run a corpus folder of its own outside the repository; the seeds in
`fuzz/corpus/<target>` are read but never written:

```bash
mkdir -p /tmp/fz/server
build-fuzz/fuzz_server /tmp/fz/server fuzz/corpus/server -dict=fuzz/dict/server.dict \
  -max_total_time=600 -timeout=10 -rss_limit_mb=4096
build-fuzz/fuzz_vt /tmp/fz/vt fuzz/corpus/vt -dict=fuzz/dict/vt.dict -max_total_time=600
```

`-jobs=N -workers=N` runs N processes. A crash leaves `crash-<hash>` in the
current folder; rerun it with `build-fuzz/fuzz_<target> crash-<hash>`.
`fuzz_server` keeps its fixture in `/tmp/redactor_fuzz_fixture` (fixed so the
dictionary can name absolute paths into it); run one `fuzz_server` per
machine, or give each its own copy of the binary and fixture.

These runs are minutes on a laptop. The bar is CPU-days per target, which
belongs on CI or a dedicated machine (OSS-Fuzz or ClusterFuzzLite run these
same entry points).

## The attack script

`tests/attack/serve_attack.py` attacks a real `redactor --serve` from outside
and must report zero handler executions and zero escapes:

```bash
tests/attack/serve_attack.py --binary build/redactor --race 20000
```
