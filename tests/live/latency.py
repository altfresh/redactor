#!/usr/bin/env python3
"""How long saves take to reach a running program: puts a harmless statement into
randomly picked functions of a project, one save at a time, and restores the files.

  latency.py LIVE BUILD_DIR SOURCE_DIR [--edits N] [--files GLOB...] [--seed N] -- PROGRAM [ARGS...]
"""
import argparse, glob, json, os, random, re, statistics, subprocess, sys, threading, time

p = argparse.ArgumentParser()
p.add_argument('live'); p.add_argument('build'); p.add_argument('source')
p.add_argument('--edits', type=int, default=30); p.add_argument('--files', nargs='*', default=['**/*.cpp'])
p.add_argument('--seed', type=int, default=1); p.add_argument('--timeout', type=float, default=60)
split = sys.argv.index('--')
a = p.parse_args(sys.argv[1:split]); program = sys.argv[split + 1:]
random.seed(a.seed)
# A definition at the start of a line whose body's brace is on the next one.
DEF = re.compile(r'^(?!(?:struct|class|namespace|enum|union|template|inline|constexpr|static inline|static constexpr|auto|static auto|extern)\b)[A-Za-z_][^\n;={}#]*\([^;{}=]*\)[^;{}=\n]*\n\{\n', re.M)
files = [f for g in a.files for f in glob.glob(os.path.join(a.source, g), recursive=True)]
places = []
for f in files:
    text = open(f, encoding='utf-8', errors='surrogateescape').read()
    places += [(f, m.end(), m.group(0).split('(')[0].split()[-1]) for m in DEF.finditer(text)]
picked = random.sample(places, min(a.edits, len(places)))
picked.sort(key=lambda e: files.index(e[0])) # an editor stays in a file for a while
live = subprocess.Popen([a.live, '-p', a.build, '-s', a.source, '--no-build', '--json', '--warm', picked[0][0], *program], stdout=subprocess.PIPE, text=True, errors='replace')
events, ready = [], threading.Condition()
def read():
    for line in live.stdout:
        if line.startswith('{"event"'):
            with ready: events.append((time.monotonic(), json.loads(line))); ready.notify()
    with ready: events.append((time.monotonic(), {'event': 'ended'})); ready.notify()
threading.Thread(target=read, daemon=True).start()
def wait(n, timeout):
    with ready: ready.wait_for(lambda: len(events) > n, timeout)
    return events[n] if len(events) > n else (0, {'event': 'timeout'})
if wait(0, 60)[1]['event'] != 'running': sys.exit(f'did not start: {events}')
rows = []
try:
    for i, (f, at, name) in enumerate(picked):
        times = os.stat(f)
        with open(f, 'rb') as h: original = h.read()
        text = original.decode('utf-8', 'surrogateescape')
        if text[:at].count('\n') < 1: continue
        edited = text[:at] + f'  {{ volatile int live_probe = {i}; (void)live_probe; }}\n' + text[at:]
        try:
            n = len(events); start = time.monotonic()
            with open(f, 'wb') as h: h.write(edited.encode('utf-8', 'surrogateescape'))
            t, e = wait(n, a.timeout)
        finally:
            n2 = len(events)
            with open(f, 'wb') as h: h.write(original)
            os.utime(f, ns=(times.st_atime_ns, times.st_mtime_ns)) # or the build takes it for changed
        rows.append({'name': name, 'file': os.path.basename(f), 'ms': (t - start) * 1000, **{k: v for k, v in e.items() if k not in ('ms', 'file')}})
        r = rows[-1]
        print(f"{r['event']:12}{r['ms']:8.0f} ms  wait {r.get('waitMs',0):5.0f} compile {r.get('compileMs',0):4.0f} = fork {r.get('forkMs',0):3.0f} front {r.get('frontMs',0):5.0f} back {r.get('backMs',0):4.0f} + ?, link {r.get('linkMs',0):3.0f} apply {r.get('applyMs',0):3.0f}  {r['file']}: {name}" + (f"  WHOLE: {r.get('wholeBecause')}" if r.get('whole') else '') + ('' if r['event'] == 'swapped' else '  ' + r.get('detail', '')[:300].replace('\n', ' | ')), flush=True)
        if e['event'] in ('timeout', 'ended', 'exited'): break
        wait(n2, a.timeout) # the restore
finally:
    live.terminate()
    try: live.wait(10) # which ends the program first
    except subprocess.TimeoutExpired: live.kill()
warm = [r['ms'] for r in rows if r['event'] == 'swapped' and r.get('waitMs', 0) < 5]
cold = [r['ms'] for r in rows if r['event'] == 'swapped' and r.get('waitMs', 0) >= 5]
print(f"{len(rows)} edits, {len(warm) + len(cold)} swapped, {len(cold)} of them waited for a first parse")
if warm: print(f"warm: median {statistics.median(warm):.0f} ms, p90 {sorted(warm)[int(len(warm) * .9)]:.0f} ms, max {max(warm):.0f} ms")
if cold: print(f"cold: median {statistics.median(cold):.0f} ms")
