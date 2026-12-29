#!/usr/bin/env python3
"""run.py SPEC.json [--secs N]  -> one function's verdict as JSON.

Verdict:
  DIFFERS       a counterexample was found (input + both outcomes).
  PROVEN_SAME   a real proof: full small-integer-domain exhaustion, OR
                (delegated) identical -O2 asm / Z3 UNSAT via prove.py.
  UNDECIDED     no diff after the effort reported (inputs, seconds).

The never-wrong rule: PROVEN_SAME is emitted ONLY from exhaustion of the whole
input domain or a prove.py proof — never from "fuzzed a while, saw nothing".
"""
import sys, json, os, subprocess, glob, time, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
INT_TOKENS = {"i8":8,"u8":8,"i16":16,"u16":16,"i32":32,"u32":32,"i64":64,"u64":64,"bool":1}

def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)

def small_domain_bits(spec):
    """Total input bits if every arg is a bounded integer/bool; else None.
    Method specs (kind=='method') have no fixed small domain -> None."""
    args = spec.get("args")
    if args is None: return None
    bits = 0
    for t in args:
        if t not in INT_TOKENS: return None
        bits += INT_TOKENS[t]
    return bits

def main():
    spec_path = os.path.abspath(sys.argv[1])
    spec = json.load(open(spec_path))
    secs = 20
    if "--secs" in sys.argv: secs = int(sys.argv[sys.argv.index("--secs")+1])
    repo = spec["repo"]; inc = f'-I{repo}/{spec.get("incdir","src")}'
    work = os.path.abspath(spec.get("work", "."))
    os.makedirs(work, exist_ok=True); os.chdir(work)

    # 1. synthesize
    r = sh([sys.executable, os.path.join(HERE,"synth.py"), spec_path])
    if r.returncode: return print(json.dumps({"verdict":"ERROR","stage":"synth","err":r.stderr[-800:]}))

    disp = spec.get("name") or f'{spec.get("class","?")}::{spec.get("method","?")}'
    verdict = {"name": disp, "verdict":"UNDECIDED"}

    # 2. builds
    b1 = sh(["g++","-O1","-std=c++20",inc,"harness.cpp","-o","h_std"])
    if b1.returncode: return print(json.dumps({"verdict":"ERROR","stage":"build_std","err":b1.stderr[-1200:]}))
    bits = small_domain_bits(spec)

    # 3a. small finite domain -> exhaustive (a real proof either way)
    if bits is not None and bits <= 24:
        # enumerate the exact byte width the decoders consume
        K = (bits+7)//8
        ex = sh(["./h_std","--exhaustive",str(K)], timeout=600)
        out = ex.stdout.strip().splitlines()
        diff = next((l for l in out if '"differ":true' in l), None)
        if diff:
            verdict.update(verdict="DIFFERS", proof="exhaustive", **json.loads(diff))
        else:
            verdict.update(verdict="PROVEN_SAME", proof=f"exhaustive over full {bits}-bit domain")
        return print(json.dumps(verdict))

    # 3b. larger domain -> coverage-guided differential fuzzing for a counterexample
    bf = sh(["clang++","-O1","-std=c++20",inc,"-DDC_LIBFUZZER","-fsanitize=fuzzer","harness.cpp","-o","h_fz"])
    cx = None; tried = 0
    if bf.returncode == 0:
        for f in glob.glob("cx_crash-*")+glob.glob("crash-*"): os.remove(f)
        # -max_len large enough to let state-machine harnesses accumulate bytes
        # across a call sequence (e.g. an overflow that only trips past a buffer
        # size); libFuzzer still starts small and grows inputs as needed.
        fz = sh(["./h_fz", f"-runs=50000000", "-max_len=4096", f"-max_total_time={secs}",
                 "-artifact_prefix=cx_"], timeout=secs+60)
        for line in (fz.stderr or "").splitlines():
            if line.strip().startswith("#") and "pulse" not in line:
                parts=line.split();
                if parts and parts[0][1:].isdigit(): tried=max(tried,int(parts[0][1:]))
        found = sorted(glob.glob("cx_crash-*")+glob.glob("crash-*"), key=os.path.getmtime)
        cx = found[-1] if found else None
    if cx:
        rp = sh(["./h_std","--replay",cx])
        line = next((l for l in rp.stdout.splitlines() if '"differ":true' in l), None)
        verdict.update(verdict="DIFFERS", proof="fuzz", counterexample_file=cx,
                       **(json.loads(line) if line else {}))
        return print(json.dumps(verdict))

    # 3c. no counterexample -> try a real proof via prove.py (asm-eq / Z3), else UNDECIDED
    prove = os.path.join(HERE,"prove.py")
    if os.path.exists(prove):
        pv = sh([sys.executable, prove, spec_path], timeout=300)
        try:
            pj = json.loads(pv.stdout.strip().splitlines()[-1])
            if pj.get("verdict") in ("PROVEN_SAME","DIFFERS"):
                return print(json.dumps({**verdict, **pj}))
        except Exception:
            pass
    verdict.update(verdict="UNDECIDED", effort={"fuzz_inputs":tried,"seconds":secs})
    return print(json.dumps(verdict))

if __name__ == "__main__":
    main()
