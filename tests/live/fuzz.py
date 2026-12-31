#!/usr/bin/env python3
"""Differential fuzzing of redactor-live.

Makes random multi-file C++20 programs and random edits to them, saves the edits
while the program runs under the engine, and compares what it prints from then on
with clean builds of the edited source by clang 23 and g++. The two clean builds
have to agree, or the program is thrown away.

  fuzz.py --self-test                 can the harness tell a difference at all?
  fuzz.py --cases                     replay tests/live/fuzz_cases (regressions)
  fuzz.py --seed 1 --programs 50      programs with seeds 1..50
  fuzz.py --replay FILE.case          one saved case; --shrink makes it smaller

The programs wait for commands: `r` starts a new epoch (which resets the state that
the workload depends on) and prints the workload's results, so a program that has
lived through edits and a fresh one print the same; `s` prints state that is never
reset, which has to have counted every `r` since the program started.
"""
import argparse, collections, ctypes, difflib, fcntl, hashlib, itertools, json, os, random, re, select, shutil, signal, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CXX = os.environ.get('LIVE_CXX', 'clang++-23')
STD = ['-std=c++20']
WARM_TIMEOUT = 60
REPLY_TIMEOUT = 15

STD_HPP = '''#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <coroutine>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <unistd.h>
#include <vector>
'''

RT_HPP = '''#pragma once
#include "std.hpp"
extern unsigned g_epoch;
extern unsigned g_lives[64];
void out(const char *format, ...);
struct Reg { Reg(const char *name, void (*run)()); };
#define LIVES(k) { static unsigned n = 0, e = 0; if (e != g_epoch) { e = g_epoch; n++; } g_lives[k] = n; }
'''

RT_CPP = '''#include "rt.hpp"
#include <sys/resource.h>
unsigned g_epoch;
unsigned g_lives[64];
static FILE *g_out;
static std::map<std::string, void (*)()> &Cases() { static std::map<std::string, void (*)()> all; return all; }
Reg::Reg(const char *name, void (*run)()) { Cases()[name] = run; }
static long g_written;
void out(const char *format, ...)
{
  va_list args;
  va_start(args, format);
  g_written += vfprintf(g_out, format, args);
  if (g_written > 8000000) { fprintf(stderr, "fuzz: too much output\\n"); _exit(99); }
  va_end(args);
}
int main(int argc, char **argv)
{
  // A program gone wrong must not take the machine with it.
  rlimit data = {400u << 20, 400u << 20}, cpu = {300, 310}, core = {0, 0};
  setrlimit(RLIMIT_DATA, &data);
  setrlimit(RLIMIT_CPU, &cpu);
  setrlimit(RLIMIT_CORE, &core);
  g_out = argc > 1 ? fopen(argv[1], "w") : stdout;
  unsigned *heap = new unsigned(0);
  char line[64];
  while (fgets(line, sizeof line, stdin)) {
    if (line[0] == 'r') {
      g_epoch++;
      ++*heap;
      for (auto &[name, run] : Cases()) { out("%s:", name.c_str()); run(); out("\\n"); }
    }
    if (line[0] == 's') {
      out("%u", *heap);
      for (unsigned n : g_lives) if (n) out(" %u", n);
      out("\\n");
    }
    if (line[0] == 'q') break;
    out(".\\n");
    fflush(g_out);
  }
  delete heap;
  out("bye\\n");
  fflush(g_out);
  return 0;
}
'''


NO_NEWLINE = '//// no newline'
MARKER, MARKER_CPP = 'zzz_marker.cpp', 'int zzz_marker;\n'


class Case:
  """files: the program as first built. steps: what each round of saves writes.
  A step is {'writes': [(path, text or None to delete), ...], 'gap': seconds between them,
  'keep': leave refused files as they are on disk, 'tags': [...]}"""
  def __init__(self, files, tus, steps, flags=None, notes='', warm=None, stale_ok=False):
    self.files, self.tus, self.steps = dict(files), list(tus), steps
    self.flags = flags or ['-g', '-O0', '-fpatchable-function-entry=5']
    self.notes, self.warm = notes, warm

  def dump(self):
    body = lambda text: [text[:-1]] if text.endswith('\n') else [text, NO_NEWLINE]
    head = {'tus': self.tus, 'flags': self.flags, 'warm': self.warm, 'notes': self.notes}
    parts = ['//// case ' + json.dumps(head)]
    for path, text in self.files.items():
      if text in (STD_HPP, RT_HPP, RT_CPP): continue
      parts += ['//// file ' + path, *body(text)]
    for step in self.steps:
      parts.append('//// step ' + json.dumps({k: v for k, v in step.items() if k != 'writes'}))
      for path, text in step['writes']: parts += ['//// save ' + path, *body(text)]
    return '\n'.join(parts) + '\n'

  @staticmethod
  def load(path):
    head, files, steps, into = {}, {'rt.hpp': RT_HPP, 'rt.cpp': RT_CPP}, [], None
    where = None
    for line in open(path, newline=''):
      m = re.match(r'//// (case|file|step|save) (.*)', line)
      if line == NO_NEWLINE + '\n':
        if isinstance(where[0], dict): where[0][where[1]] = where[0][where[1]][:-1]
        else: where[0][where[1]][1] = where[0][where[1]][1][:-1]
        continue
      if not m:
        if where: where[0][where[1]] = where[0][where[1]] + line if isinstance(where[0], dict) else where[0][where[1]]
        if where and isinstance(where[0], list): where[0][where[1]][1] += line
        continue
      kind, rest = m.groups()
      if kind == 'case': head = json.loads(rest)
      elif kind == 'file': files[rest] = ''; where = (files, rest)
      elif kind == 'step': steps.append({**json.loads(rest), 'writes': []}); where = None
      elif kind == 'save': steps[-1]['writes'].append([rest, '']); where = (steps[-1]['writes'], len(steps[-1]['writes']) - 1)
    return Case(files, head['tus'], steps, head.get('flags'), head.get('notes', ''), head.get('warm'))


class Builder:
  """Clean builds, with every object kept by the hash of what went into it."""
  def __init__(self, dir):
    self.dir = dir
    self.cache = os.path.join(dir, 'cache')
    os.makedirs(self.cache, exist_ok=True)
    self.compiles = 0
    self.outputs = {}
    self.pch()

  def pch(self):
    self.inc = os.path.join(self.dir, 'inc')
    os.makedirs(self.inc, exist_ok=True)
    std = os.path.join(self.inc, 'std.hpp')
    if os.path.exists(std) and open(std).read() == STD_HPP and os.path.exists(std + '.gch') and os.path.exists(std + '.pch'): return
    open(std, 'w').write(STD_HPP)
    subprocess.run(['g++', *STD, '-O0', '-w', '-x', 'c++-header', std, '-o', std + '.gch'], check=True)
    subprocess.run([CXX, *STD, '-O0', '-w', '-x', 'c++-header', std, '-o', std + '.pch'], check=True)

  def command(self, compiler):
    std = os.path.join(self.inc, 'std.hpp')
    return ([compiler, *STD, '-O0', '-w', '-I', self.inc, '-include', std] if compiler == 'g++' else
            [compiler, *STD, '-O0', '-w', '-I', self.inc, '-include-pch', std + '.pch'])

  def build(self, compiler, files, tus):
    """The path of the program, or (None, errors)."""
    shared = [(p, t) for p, t in sorted(files.items()) if p not in tus]
    objects, jobs = [], []
    tree = None
    for tu in tus:
      obj = self.object(compiler, tu, files, shared)
      objects.append(obj)
      if not os.path.exists(obj): jobs.append((tu, obj))
    exe = os.path.join(self.cache, hashlib.sha1(' '.join(objects).encode()).hexdigest() + '.exe')
    if os.path.exists(exe): return exe, ''
    if jobs:
      tree = tempfile.mkdtemp(dir=self.dir)
      write_tree(tree, files)
    try:
      for tu, obj in jobs:
        error = self.compile(compiler, tree, tu, obj)
        if error: return None, error
      r = subprocess.run([compiler, *objects, '-o', exe, '-pthread'], capture_output=True, text=True, errors='replace')
      if r.returncode: return None, r.stderr
      return exe, ''
    finally:
      if tree: shutil.rmtree(tree, ignore_errors=True)

  def sanitized(self, files, tus):
    """What the sanitizers have to say of a program; '' if nothing."""
    tree = tempfile.mkdtemp(dir=self.dir)
    try:
      write_tree(tree, files)
      objects = []
      flags = ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-g1']
      for tu in tus:
        obj = os.path.join(tree, tu + '.o')
        # Not with the precompiled header: it was made without the sanitizers.
        text = files[tu].replace('rlimit data = {400u << 20, 400u << 20}', 'rlimit data = {RLIM_INFINITY, RLIM_INFINITY}')
        with open(os.path.join(tree, tu), 'w') as f: f.write(text)
        r = subprocess.run([CXX, *STD, *flags, '-w', '-I', self.inc, '-I', tree, '-c', os.path.join(tree, tu), '-o', obj], capture_output=True, text=True, errors='replace')
        if r.returncode: return 'does not build: ' + r.stderr[:500]
        objects.append(obj)
      exe = os.path.join(tree, 'program')
      subprocess.run([CXX, *flags, *objects, '-o', exe, '-pthread'], check=True)
      r = subprocess.run([exe], input='r\nr\nr\nq\n', capture_output=True, text=True, errors='replace', timeout=60, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:detect_stack_use_after_return=1'})
      return '' if r.returncode == 0 else f'status {r.returncode}: ' + r.stderr[:1500]
    finally: shutil.rmtree(tree, ignore_errors=True)

  def run(self, exe):
    try:
      r = subprocess.run([exe], input='r\nr\nq\n', capture_output=True, text=True, errors='replace', timeout=20)
    except subprocess.TimeoutExpired:
      return None, 'timeout'
    if r.returncode: return None, f'exit status {r.returncode}'
    parts = r.stdout.split('.\n')
    if len(parts) != 3 or parts[0] != parts[1]: return None, 'a second run prints something else: ' + first_difference(parts[0], parts[1] if len(parts) > 1 else '')
    return parts[0], ''

  def ahead(self, versions, tus):
    """Compiles what clean builds of these versions need, two at a time."""
    jobs = {}
    for files in versions:
      shared = [(p, t) for p, t in sorted(files.items()) if p not in tus]
      for tu in tus:
        obj = self.object(CXX, tu, files, shared)
        if not os.path.exists(obj): jobs.setdefault(obj, (tu, files))
    left = list(jobs.items())
    def work():
      while left:
        try: obj, (tu, files) = left.pop(0)
        except IndexError: return
        tree = tempfile.mkdtemp(dir=self.dir)
        write_tree(tree, files)
        self.compile(CXX, tree, tu, obj) # an error comes up again when it's needed
        shutil.rmtree(tree, ignore_errors=True)
    threads = [threading.Thread(target=work) for _ in range(2)]
    for t in threads: t.start()
    for t in threads: t.join()

  def object(self, compiler, tu, files, shared):
    return os.path.join(self.cache, hashlib.sha1(repr((compiler, tu, files[tu], shared if tu != 'rt.cpp' else '')).encode()).hexdigest() + '.o')

  def compile(self, compiler, tree, tu, obj):
    self.compiles += 1
    part = f'{obj}.{threading.get_ident()}.part'
    r = subprocess.run([*self.command(compiler), '-I', tree, '-c', os.path.join(tree, tu), '-o', part], capture_output=True, text=True, errors='replace')
    if r.returncode == 0: os.rename(part, obj); return ''
    if os.path.exists(part): os.unlink(part)
    return r.stderr or f'killed ({r.returncode})'

  def expected(self, files, tus, both=True):
    """What a clean build prints: (text, '') or (None, why the program is no good).
    Not `both`: by clang alone, for now; whoever finds a difference has to ask g++ too."""
    key = hashlib.sha1(repr((sorted(files.items()), tus)).encode()).hexdigest()
    if key in self.outputs: return self.outputs[key]
    if not both:
      if key + 'c' not in self.outputs:
        exe, error = self.build(CXX, files, tus)
        result = self.run(exe) if exe else (None, 'clang: does not build: ' + error[:1500])
        if result[0] is None: return result
        self.outputs[key + 'c'] = result
      return self.outputs[key + 'c']
    got = {}
    def one(compiler):
      exe, error = self.build(compiler, files, tus)
      got[compiler] = self.run(exe) if exe else (None, 'does not build: ' + error)
    other = threading.Thread(target=one, args=('g++',))
    other.start()
    one(CXX)
    other.join()
    a, b = got[CXX], got['g++']
    if a[0] is None or b[0] is None: result = (None, 'clang: ' + a[1][:1500] + ' g++: ' + b[1][:1500])
    elif a[0] != b[0]: result = (None, 'the compilers disagree: ' + first_difference(a[0], b[0]))
    else: result = a
    if result[0] is not None: self.outputs[key] = result
    return result


def write_tree(dir, files):
  for path, text in files.items():
    full = os.path.join(dir, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, 'w') as f: f.write(text)


def first_difference(a, b):
  for x, y in zip(a.split('\n'), b.split('\n')):
    if x != y: return f'{x[:300]!r} / {y[:300]!r}'
  return f'{len(a)} / {len(b)} characters'


LIBC = ctypes.CDLL(None)


def die_with_parent():
  """Run in the engine's process: if this harness is killed, it goes too. The program then sees its input end."""
  LIBC.prctl(1, signal.SIGKILL)


class Dead(Exception):
  pass


class Live:
  """The program under the engine."""
  def __init__(self, options, dir, case):
    self.dir = dir
    self.src, self.obj = os.path.join(dir, 'src'), os.path.join(dir, 'obj')
    self.events, self.ready = [], threading.Condition()
    self.error = ''
    self.process = None
    shutil.rmtree(dir, ignore_errors=True)
    os.makedirs(self.obj)
    write_tree(self.src, {**case.files, MARKER: MARKER_CPP})
    commands, objects = [], []
    tus = [*case.tus, MARKER] # one more, which only the engine sees: see settle()
    for tu in tus:
      obj = os.path.join(self.obj, tu + '.o')
      os.makedirs(os.path.dirname(obj), exist_ok=True)
      objects.append(obj)
      commands.append({'directory': self.obj, 'file': os.path.join(self.src, tu), 'output': obj,
                       'arguments': [CXX, *STD, *case.flags, '-I', options.builder.inc, '-I', self.src, '-o', obj, '-c', os.path.join(self.src, tu)]})
    json.dump(commands, open(os.path.join(self.obj, 'compile_commands.json'), 'w'))
    self.exe = os.path.join(dir, 'program')
    shared = sorted((p, t) for p, t in case.files.items() if p not in case.tus)
    keep = {c['output']: os.path.join(options.builder.cache, hashlib.sha1(repr((c['arguments'], case.files.get(tu, MARKER_CPP), shared if tu not in ('rt.cpp', MARKER) else '')).encode()).hexdigest() + '.live.o')
            for tu, c in zip(tus, commands)}
    needed = [c for c in commands if not os.path.exists(keep[c['output']])]
    for i in range(0, len(needed), 2):
      running = [subprocess.Popen(c['arguments'], stderr=subprocess.PIPE, text=True, errors='replace') for c in needed[i:i + 2]]
      errors = [r.communicate()[1] for r in running]
      for r, e in zip(running, errors):
        if r.returncode: raise ValueError('the first build failed: ' + e[:2000])
      for c in needed[i:i + 2]: shutil.copy(c['output'], keep[c['output']])
    for c in commands: shutil.copy(keep[c['output']], c['output'])
    subprocess.run([CXX, *objects, '-o', self.exe, '-pthread'], check=True)

    self.answers = os.path.join(dir, 'answers')
    os.mkfifo(self.answers)
    self.answers_fd = os.open(self.answers, os.O_RDONLY | os.O_NONBLOCK)
    self.buffer = b''
    warm = []
    for path in case.warm or []: warm += ['--warm', os.path.join(self.src, path)]
    self.stderr = open(os.path.join(dir, 'stderr'), 'w')
    self.process = subprocess.Popen([options.live, '-p', self.obj, '-s', self.src, '--no-build', '--json', *warm, self.exe, self.answers],
                                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.stderr, preexec_fn=die_with_parent)
    threading.Thread(target=self.read_events, daemon=True).start()
    if self.wait_event(0, 30).get('event') != 'running': raise Dead(f'did not start: {self.events}')
    self.runs = 0

  def read_events(self):
    for line in self.process.stdout:
      try: event = json.loads(line)
      except ValueError: event = {'event': 'garbage', 'detail': line.decode(errors='replace')}
      event['at'] = time.monotonic()
      with self.ready: self.events.append(event); self.ready.notify_all()
    with self.ready: self.events.append({'event': 'ended', 'at': time.monotonic()}); self.ready.notify_all()

  def wait_event(self, n, timeout):
    with self.ready:
      self.ready.wait_for(lambda: len(self.events) > n, timeout)
      return self.events[n] if len(self.events) > n else {}

  def save(self, path, text, atomic=False):
    full = os.path.join(self.src, path)
    data = text.encode()
    if atomic:
      with open(full + '.tmp~', 'wb') as f: f.write(data)
      os.rename(full + '.tmp~', full)
    else:
      with open(full, 'wb') as f: f.write(data)

  def settle(self, seen, paths, timeout):
    """The last event about each path once the engine has worked through every save so far; None for one it never answered.
    The marker is saved after them and sorts last, and the engine takes what it finds waiting in order of path,
    so its answer to the marker is its last."""
    marked = time.monotonic()
    self.save(MARKER, MARKER_CPP)
    full = os.path.join(self.src, MARKER)
    deadline = marked + timeout
    while True:
      with self.ready: events = self.events[seen:]
      if any(e['event'] in ('ended', 'exited') for e in events): raise Dead(self.describe_end())
      if any(e.get('file') == full and e['at'] >= marked for e in events): break
      if time.monotonic() > deadline: return {p: None for p in paths}
      self.wait_event(seen + len(events), 0.2)
    last = {p: None for p in paths}
    for e in events:
      for p in paths:
        if e.get('file') == os.path.join(self.src, p) and e['at'] >= self.saved_at.get(p, 0): last[p] = e
    return last

  def describe_end(self):
    ends = [e for e in self.events if e['event'] in ('exited', 'error')]
    try: code = self.process.wait(5)
    except subprocess.TimeoutExpired: code = 'still running'
    return f"program: {ends[-1].get('detail') if ends else 'no exit event'}, engine status {code}"

  def ask(self, command, timeout=REPLY_TIMEOUT):
    try:
      self.process.stdin.write(command.encode() + b'\n')
      self.process.stdin.flush()
    except BrokenPipeError:
      raise Dead(self.describe_end())
    deadline = time.monotonic() + timeout
    end = b'bye\n' if command == 'q' else b'.\n'
    while True:
      if self.buffer == end or self.buffer.endswith(b'\n' + end):
        text, self.buffer = self.buffer[:-len(end)].decode(errors='replace'), b''
        if command == 'r': self.runs += 1
        return text
      if any(e['event'] in ('ended', 'exited') for e in self.events[-2:]) and not select.select([self.answers_fd], [], [], 0.05)[0]:
        raise Dead(self.describe_end())
      if time.monotonic() > deadline: raise TimeoutError
      if select.select([self.answers_fd], [], [], 0.05)[0]:
        got = os.read(self.answers_fd, 65536)
        if got: self.buffer += got
        elif any(e['event'] in ('ended', 'exited') for e in self.events[-2:]): raise Dead(self.describe_end())
        else: time.sleep(0.01)

  def close(self):
    if self.process and self.process.poll() is None:
      self.process.terminate()
      try: self.process.wait(5)
      except subprocess.TimeoutExpired: self.process.kill(); self.process.wait()
    if self.process:
      try: self.process.stdin.close()
      except BrokenPipeError: pass
    if hasattr(self, 'answers_fd'): os.close(self.answers_fd)
    if hasattr(self, 'stderr'): self.stderr.close()


def without_edit(text, old, new):
  """`text` with the edit that made `new` of `old` taken back out, as far as it can be found."""
  a, b = old.split('\n'), new.split('\n')
  for kind, a0, a1, b0, b1 in reversed(difflib.SequenceMatcher(None, a, b, False).get_opcodes()):
    if kind == 'equal': continue
    for around in (3, 2, 1):
      before, after = b[max(b0 - around, 0):b0], b[b1:b1 + around]
      was, back = '\n'.join(['', *before, *b[b0:b1], *after, '']), '\n'.join(['', *before, *a[a0:a1], *after, ''])
      if text.count(was) == 1:
        text = text.replace(was, back)
        break
  return text


def oom_kills():
  """How often the kernel killed something in the memory cap this runs under (see build-live-work/capped)."""
  try:
    group = open('/proc/self/cgroup').read().strip().split('::')[1]
    for dir in (group, os.path.dirname(group)):
      for line in open('/sys/fs/cgroup' + dir + '/memory.events'):
        if line.startswith('oom_kill ') and int(line.split()[1]): return int(line.split()[1])
  except (OSError, IndexError): pass
  return 0


class Failure:
  def __init__(self, kind, step, why, tags): self.kind, self.step, self.why, self.tags = kind, step, why, tags


def play(options, case, *rest):
  before = oom_kills()
  result = attempt(options, case, *rest)
  if result is not None and oom_kills() != before: return 'infra: something was killed for memory'
  if isinstance(result, Failure) and re.search(r'status (137|152|-9)\b', result.why): return 'infra: killed (137: from outside, 152: its own CPU limit): ' + result.why
  return result


def attempt(options, case, counts=None, on_refusal=None, validity=None):
  """Runs a case. None if all is well, a Failure, or a string: why the case is no good."""
  counts = counts if counts is not None else collections.Counter()
  builder = options.builder
  current = dict(case.files) # what the program should be running
  if builder.expected(current, case.tus)[0] is None: return 'invalid: ' + builder.expected(current, case.tus)[1]
  versions, version = [], dict(case.files)
  for step in case.steps:
    if step.get('bad'): continue
    version = {**version, **{p: t for p, t in step['writes']}}
    versions.append(version)
  builder.ahead(versions, case.tus)
  live = None
  try:
    try: live = Live(options, os.path.join(options.dir, 'live'), case)
    except ValueError as e: return 'invalid: ' + str(e)
    except Dead as e: return Failure('CRASH', -1, str(e), ['start'])
    stale = {} # path -> the text on disk that was refused, and left there
    skip_first = any(s.get('at_once') for s in case.steps[:1])
    if not skip_first:
      try:
        text = live.ask('r')
      except (Dead, TimeoutError) as e: return Failure('CRASH', -1, f'before any edit: {e}', ['start'])
      if text != builder.expected(current, case.tus)[0]: return 'invalid: the unedited program differs: ' + first_difference(text, builder.expected(current, case.tus)[0])
    for n, step in enumerate(case.steps):
      tags = step.get('tags', [])
      if all(t == {**current, **stale}.get(p) for p, t in step['writes']) and step.get('gap') is None and not step.get('must'): counts['nothing-left'] += 1; continue
      final = {p: t for p, t in step['writes']}
      wanted = {**current, **stale, **final}
      bad_code = step.get('bad', False)
      want = (None, '') if bad_code else builder.expected(wanted, case.tus, both=False)
      if want[0] is None and not bad_code:
        counts['invalid-edit'] += 1
        if validity is not None: validity.append(want[1])
        if step.get('must'): return 'invalid: ' + want[1]
        continue
      counts['edits'] += len(step['writes'])
      seen = len(live.events)
      live.saved_at = {}
      for i, (path, text) in enumerate(step['writes']):
        if i and step.get('gap'): time.sleep(step['gap'])
        live.saved_at[path] = time.monotonic()
        live.save(path, text, step.get('atomic', False))
      try:
        last = live.settle(seen, final, options.timeout)
        lost = [p for p, e in last.items() if e is None]
        if lost:
          # Is the program still there?
          try: live.ask('r')
          except TimeoutError: return Failure('HANG', n, f'no answer for {lost} and the program hangs', tags)
          return Failure('HANG', n, f'no answer for {lost} in {options.timeout} s; events: {[e["event"] for e in live.events[seen:]]}', tags)
        kinds = {p: e['event'] for p, e in last.items()}
        refused = {p for p, k in kinds.items() if k in ('needs-build', 'bad-code')}
        for p, e in last.items():
          counts[e['event']] += 1
          if e['event'] == 'swapped': options.latency.append(e['ms'])
          if p in refused and on_refusal: on_refusal(e['event'], e.get('detail', ''), tags)
          if e['event'] == 'bad-code' and not bad_code:
            return Failure('REFUSAL', n, 'valid code called bad: ' + e.get('detail', '')[:1500], tags)
        accepted = {**current, **{p: t for p, t in final.items() if p not in refused}}
        allowed = []
        if not refused and not bad_code: allowed.append(want[0])
        if refused or stale:
          partly = builder.expected(accepted, case.tus, both=False)
          if partly[0] is not None: allowed.append(partly[0])
        # In a burst whose last version is refused, an earlier one may have been taken.
        between = [(path, t) for path, t in step['writes'] if path in refused and t != final[path]]
        if between and not bad_code:
          for path, t in between:
            older = builder.expected({**accepted, path: t}, case.tus, both=False)
            if older[0] is not None: allowed.append(older[0])
        # Of files saved together, those before the refused one may be in already. Then it has to say so.
        said_partly = any('already swapped in' in note for e in last.values() for note in e.get('notes', []))
        if said_partly and not bad_code:
          # Each of them as it was, or as it was at one of its saves.
          versions = [[(p, t) for t in dict.fromkeys([current[p], *(t for q, t in step['writes'] if q == p)])] for p in sorted(refused)]
          for some in itertools.islice(itertools.product(*versions), 100):
            part = builder.expected({**accepted, **dict(some)}, case.tus, both=False)
            if part[0] is not None: allowed.append(part[0])
        got = [live.ask('r')]
        if step.get('again', True): got.append(live.ask('r'))
        got = got[-1] if options.last_only else got[0] if got[0] not in allowed else got[-1]
        if allowed and got not in allowed:
          for files in (wanted, accepted):
            if builder.expected(files, case.tus)[0] is None: return 'invalid: ' + builder.expected(files, case.tus)[1]
          return Failure('WRONG', n, f'events {kinds}; program / clean: ' + first_difference(got, allowed[0]), tags)
        survived = live.ask('s').split()
        if any(int(x) != live.runs for x in survived[:1] + (survived[1:] if not step.get('lives_vary') else [])):
          return Failure('WRONG', n, f'state lost: {survived} after {live.runs} runs', tags)
      except Dead as e: return Failure('CRASH', n, str(e), tags)
      except TimeoutError: return Failure('HANG', n, 'the program does not answer', tags)
      current = accepted
      for p in final: stale.pop(p, None)
      if refused:
        if step.get('keep'): stale.update({p: final[p] for p in refused})
        else:
          # What comes later goes on without the edit. (The case is changed, so that it's saved as it was run.)
          for later in case.steps[n + 1:]:
            later['writes'] = [[p, without_edit(t, current[p], final[p]) if p in refused else t] for p, t in later['writes']]
          # Back to what the program runs, which must be recognized as such.
          seen = len(live.events)
          for p in refused: live.saved_at[p] = time.monotonic(); live.save(p, current[p])
          try: last = live.settle(seen, {p: 1 for p in refused}, options.timeout)
          except Dead as e: return Failure('CRASH', n, 'after a refusal: ' + str(e), tags)
          for p, e in last.items():
            if e is None: return Failure('HANG', n, f'no answer to restoring {p}', tags)
            if (said_partly or between) and e['event'] == 'needs-build': return None # what is in can't be taken out again: only a build knows what comes next
            if e['event'] not in ('unchanged', 'needs-build') + (('swapped',) if between or said_partly else ()): return Failure('WRONG', n, f"restoring {p} after a refusal: {e['event']}", tags)
    if builder.expected(current, case.tus)[0] is None: return 'invalid: ' + builder.expected(current, case.tus)[1]
    try:
      live.ask('q')
      end = time.monotonic() + 10
      while not any(e['event'] == 'exited' for e in live.events) and time.monotonic() < end: time.sleep(0.01)
      exits = [e for e in live.events if e['event'] == 'exited']
      if not exits: return Failure('HANG', len(case.steps) - 1, 'the program does not end', ['exit'])
      if exits[0].get('detail') != 'status 0': return Failure('CRASH', len(case.steps) - 1, 'at exit: ' + exits[0].get('detail', ''), ['exit'])
    except Dead as e:
      if not any(e2.get('detail') == 'status 0' for e2 in live.events): return Failure('CRASH', len(case.steps) - 1, 'at exit: ' + str(e), ['exit'])
    except TimeoutError: return Failure('HANG', len(case.steps) - 1, 'the program does not end', ['exit'])
    return None
  finally:
    if live: live.close()


# ---- Shrinking ---------------------------------------------------------------

def shrink(options, case, failure, budget, log):
  """Removes steps, files, paragraphs and lines for as long as it still fails the same way."""
  end = time.monotonic() + budget
  tries = 0
  steps = [dict(s) for s in case.steps[:max(failure.step, 0) + 1]]
  best = Case(case.files, case.tus, steps, case.flags, case.notes, case.warm)

  def fails(candidate):
    nonlocal tries
    if time.monotonic() > end: return False
    tries += 1
    result = play(options, candidate)
    same = isinstance(result, Failure) and result.kind == failure.kind
    if same and options.out: open(options.out, 'w').write(candidate.dump())
    return same

  def copy(c): return Case(c.files, c.tus, [dict(s) for s in c.steps], c.flags, c.notes, c.warm)

  i = len(best.steps) - 2
  while i >= 0:
    c = copy(best)
    # What the step changed in a file is part of the program from the start then.
    gone = c.steps.pop(i)
    if fails(c): best = c
    else:
      c = copy(best); gone = c.steps.pop(i)
      for p, t in gone['writes']:
        if t is not None and not gone.get('bad') and not gone.get('keep'): c.files[p] = t
      if fails(c): best = c
    i -= 1

  # The edit itself: other files of the last step, then the parts of it that aren't needed.
  last = best.steps[-1]['writes']
  if len(last) == len({p for p, _ in last}):
    for path in [p for p, _ in last]:
      if len(best.steps[-1]['writes']) == 1: break
      c = copy(best)
      c.steps[-1]['writes'] = [w for w in c.steps[-1]['writes'] if w[0] != path]
      if fails(c): best = c; continue
      c = copy(best) # or as part of the program from the start
      c.files[path] = next(t for p, t in c.steps[-1]['writes'] if p == path)
      c.steps[-1]['writes'] = [w for w in c.steps[-1]['writes'] if w[0] != path]
      if len(c.steps) == 1 and fails(c): best = c
    for path in [p for p, _ in best.steps[-1]['writes']]:
      before = best.files.get(path, '')
      for s in best.steps[:-1]:
        for p, t in s['writes']: before = t if p == path else before
      old = before.splitlines(True)
      i = 0
      while True:
        new = next(t for p, t in best.steps[-1]['writes'] if p == path).splitlines(True)
        hunks = [h for h in difflib.SequenceMatcher(None, old, new, False).get_opcodes() if h[0] != 'equal']
        if i >= len(hunks) or len(hunks) == 1: break
        _, a0, a1, b0, b1 = hunks[i]
        c = copy(best)
        c.steps[-1]['writes'] = [[p, ''.join(new[:b0] + old[a0:a1] + new[b1:]) if p == path else t] for p, t in c.steps[-1]['writes']]
        if fails(c): best = c
        else: i += 1

  for tu in [t for t in best.tus if t != 'rt.cpp']:
    if any(p == tu for s in best.steps for p, _ in s['writes']): continue
    c = copy(best); c.tus.remove(tu); del c.files[tu]
    if fails(c): best = c

  def versions(c, path):
    return ([c.files[path]] if path in c.files else []) + [t for s in c.steps for p, t in s['writes'] if p == path]

  def without(c, path, pieces, split, join):
    c = copy(c)
    def cut(text):
      left = list(pieces)
      kept = []
      for piece in split(text):
        if piece in left: left.remove(piece)
        else: kept.append(piece)
      return join(kept)
    if path in c.files: c.files[path] = cut(c.files[path])
    for s in c.steps: s['writes'] = [[p, cut(t) if p == path else t] for p, t in s['writes']]
    return c

  paragraphs = (lambda t: re.split(r'\n\n+', t.strip('\n')), lambda ps: '\n\n'.join(ps) + '\n')
  lines = (lambda t: t.rstrip('\n').split('\n'), lambda ls: '\n'.join(ls) + '\n')
  for split, join in (paragraphs, lines, lines):
    for path in [p for p in best.files if p not in ('rt.cpp', 'rt.hpp', 'std.hpp')]:
      pieces = [x for x in dict.fromkeys(x for t in versions(best, path) for x in split(t)) if x.strip() and not x.startswith('#include "rt.hpp"')]
      size = max(1, len(pieces) // 2)
      while size and pieces and time.monotonic() < end:
        i, changed = 0, False
        while i < len(pieces):
          part = pieces[i:i + size]
          c = without(best, path, part, split, join)
          if fails(c): best = c; pieces = pieces[:i] + pieces[i + size:]; changed = True
          else: i += size
        size = size // 2
  log(f'shrunk in {tries} tries')
  return best


# ---- Programs ----------------------------------------------------------------

PROG_HPP = '''#pragma once
#include "rt.hpp"
struct Err { unsigned code; };
struct ErrA : Err { ErrA(unsigned c) : Err{c} {} };
struct ErrB : std::runtime_error { unsigned code; ErrB(unsigned c) : std::runtime_error("b" + std::to_string(c & 255)), code(c) {} };
#define LOG_LINE(x) out(" %d:%u", __LINE__, (unsigned)(x) & 0xffu)
#define CHECKED(x) ((x) != 0xdeadu ? (unsigned)__LINE__ : 0u)
struct Big { unsigned a[20]; long double d; };
struct Bits { unsigned x : 3; unsigned y : 11; signed z : 6; unsigned long long w : 40; };
struct Trace { unsigned &to; unsigned tag; Trace(unsigned &t, unsigned g) : to(t), tag(g) { to = to * 33 + tag; } ~Trace() { to = to * 31 + tag; } Trace(const Trace &) = delete; };
template <class T> T tmix(T a, T b) { return (T)(a * 3 + (b ^ (T)0x55)); }
template <class T, int N> struct TBox { T v[N]; explicit TBox(unsigned s) { for (int i = 0; i < N; i++) v[i] = (T)(s + (unsigned)i * 7u); } unsigned sum() const { unsigned r = 0; for (const T &x : v) r = r * 5 + (unsigned)x; return r; } };
template <class F> unsigned tapply(F f, unsigned x) { return f(x) + 1; }
template <int N> unsigned tcount() { static unsigned n = 0, e = 0; if (e != g_epoch) { e = g_epoch; n = N; } return ++n; }
inline unsigned icount(unsigned x) { static unsigned n = 0, e = 0; if (e != g_epoch) { e = g_epoch; n = 0; } n += x & 15; return n; }
inline unsigned imix(unsigned a, unsigned b) { return (a << 3) ^ (b >> 2) ^ 0x1234u; }
struct Gen {
  struct promise_type {
    unsigned value = 0;
    Gen get_return_object() { return Gen{std::coroutine_handle<promise_type>::from_promise(*this)}; }
    std::suspend_always initial_suspend() { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    std::suspend_always yield_value(unsigned v) { value = v; return {}; }
    void return_void() {}
    void unhandled_exception() { std::terminate(); }
  };
  std::coroutine_handle<promise_type> h;
  explicit Gen(std::coroutine_handle<promise_type> c) : h(c) {}
  Gen(Gen &&o) noexcept : h(std::exchange(o.h, {})) {}
  Gen &operator=(Gen &&o) noexcept { if (h) h.destroy(); h = std::exchange(o.h, {}); return *this; }
  ~Gen() { if (h) h.destroy(); }
  bool next() { h.resume(); return !h.done(); }
  unsigned value() const { return h.promise().value; }
};
unsigned vsum(int n, ...);
Big mkbig(unsigned s, long double d);
unsigned usebig(Big b);
'''

LIB_CPP = '''#include "prog.hpp"
unsigned vsum(int n, ...)
{
  va_list args;
  va_start(args, n);
  unsigned r = 0;
  for (int i = 0; i < n; i++) r = r * 7 + va_arg(args, unsigned);
  va_end(args);
  return r;
}

Big mkbig(unsigned s, long double d)
{
  Big b;
  for (unsigned i = 0; i < 20; i++) b.a[i] = s + i * i;
  b.d = d;
  return b;
}

unsigned usebig(Big b)
{
  unsigned r = (unsigned)b.d;
  for (unsigned x : b.a) r = r * 3 + x;
  return r;
}
'''


# Statements that leave something behind: not for code that runs on other threads, or not equally often in every epoch.
IMPURE = {'state', 'trace', 'inl', 'tcount', 'thread', 'call', 'line', 'tls', 'sfn', 'overload', 'memfn'}


class Fn:
  """A function as the edits see it: a head, statements on `v`, an end."""
  def __init__(self, head, stmts, level, vars, start='unsigned v = a * 2654435761u + b;', end='return v;', name='', kind='free', pre='', post='', holds=True):
    self.head, self.stmts, self.level, self.vars = head, stmts, level, vars
    self.start, self.end, self.name, self.kind, self.pre, self.post = start, end, name, kind, pre, post
    self.gap = ''

  def text(self):
    body = ''.join('  ' + s.replace('\n', '\n  ') + '\n' for s in [self.start, *self.stmts, self.end] if s)
    return f'{self.gap}{self.pre}{self.head}\n{{\n{body}}}{self.post}\n'

  def clone(self):
    f = Fn(self.head, list(self.stmts), self.level, self.vars, self.start, self.end, self.name, self.kind, self.pre, self.post)
    f.gap = self.gap
    return f


class Tweak:
  """A declaration outside function bodies with a number in it (`@`) that edits change."""
  def __init__(self, kind, form, value): self.kind, self.form, self.value = kind, form, value
  def text(self): return self.form.replace('@', str(self.value))
  def clone(self): return Tweak(self.kind, self.form, self.value)


class Program:
  def __init__(self, rng, avoid=()):
    self.r = rng
    self.avoid = set(avoid)
    self.n = 0
    self.files = {}   # path -> chunks, each a string or a Fn
    self.decls = []   # of prog.hpp
    self.callable = [] # (level, path or None, call format with {0} {1})
    self.lives = 0
    self.tags = []
    self.level = 0
    self.focus = None # the file being worked on
    self.make()

  def id(self):
    self.n += 1
    return self.n

  # -- Expressions of unsigned type, without side effects, and statements on `v`.
  def const(self):
    r = self.r
    return r.choice([str(r.randrange(10)) + 'u', str(r.randrange(1 << 32)) + 'u', hex(r.randrange(1 << 16)) + 'u'])

  def expr(self, vars, depth=2):
    r = self.r
    if depth <= 0 or r.random() < .25: return r.choice(vars) if r.random() < .65 else self.const()
    a, b = self.expr(vars, depth - 1), self.expr(vars, depth - 1)
    k = r.randrange(9)
    if k < 5: return f'({a} {"+-*^|&"[r.randrange(6)]} {b})'
    if k == 5: return f'({a} {r.choice(["<<", ">>"])} {r.randrange(1, 31)})'
    if k == 6: return f'({a} {r.choice("/%")} (1u + ({b} & 15u)))'
    if k == 7: return f'({a} {r.choice(["<", ">", "==", "<="])} {b} ? {self.expr(vars, depth - 1)} : {self.const()})'
    return f'(~{a})'

  above = None # the functions of this file that are defined before the one being edited

  def stmt(self, vars, path, level, depth=1, calls=True):
    r = self.r
    e = lambda d=2: self.expr(vars, d)
    i = self.id()
    inner = lambda extra=(), n=2, c=False: ' '.join(self.stmt(vars + list(extra), path, level, depth - 1, c) for _ in range(r.randrange(1, n + 1)))
    kinds = ['set'] * 4 + ['if', 'for', 'switch', 'lambda', 'lambda_val', 'lambda_nest', 'function', 'vector', 'string', 'bind', 'bindmap', 'tmpl', 'tbox', 'tapply',
             'inl', 'longdouble', 'vsum', 'big', 'bits', 'try', 'trynest', 'table', 'cexpr', 'state', 'localstruct', 'localvirt', 'trace', 'raii', 'line', 'thread', 'sfn', 'cstrings', 'variant',
             'tcount', 'overload', 'slambda', 'initlist', 'optional', 'ptr', 'dtor_static', 'sort', 'genericlambda', 'goto', 'func', 'memfn', 'while', 'tls']
    if calls: kinds += ['call'] * 8
    kinds = [k for k in kinds if k not in self.avoid]
    k = r.choice(kinds)
    if depth <= 0 and k in ('if', 'for', 'switch', 'try', 'trynest', 'while'): k = 'set'
    self.tags.append(k)
    if k == 'set': return f'v {r.choice(["+=", "^=", "-=", "*=", "="])} {e(3)};' if r.random() < .8 else f'v = (v << 5) ^ {e(3)};'
    if k == 'if': return f'if ({e()} {r.choice(["<", ">", "!="])} {e()}) {{ {inner()} }} else {{ {inner(n=1)} }}'
    if k == 'for': return f'for (unsigned i{i} = 0; i{i} < {r.randrange(1, 5)}; i{i}++) {{ {inner([f"i{i}"])} }}'
    if k == 'while': return f'{{ unsigned w{i} = {r.randrange(1, 4)}; while (w{i}--) {{ {inner([f"w{i}"])} }} }}'
    if k == 'switch': return f'switch ({e()} & 7u) {{ case 0: v += {e(1)}; break; case 1: v ^= {e(1)}; [[fallthrough]]; case 2: v *= 3u; break; case 5: v -= {e(1)}; break; case 6: v += 9u; break; default: v ^= {self.const()}; }}'
    if k == 'lambda': return f'{{ auto l{i} = [&](unsigned x{i}) {{ v += {self.expr(vars + [f"x{i}"], 2)}; return x{i} ^ v; }}; v ^= l{i}({e(1)}); }}'
    if k == 'lambda_val': return f'{{ unsigned c{i} = {e()}; auto l{i} = [c{i}, k = {self.const()}](unsigned x) mutable {{ c{i} += x; return c{i} * k; }}; v += l{i}({e(1)}); v ^= l{i}(3u); }}'
    if k == 'lambda_nest': return f'{{ auto l{i} = [=](unsigned x) {{ auto m = [x](unsigned y) {{ return x * {self.const()} + y; }}; return m({e(1)}) ^ m(x); }}; v += l{i}({e(1)}); }}'
    if k == 'genericlambda': return f'{{ auto l{i} = [&](auto x) {{ return (unsigned)(x + (decltype(x)){r.randrange(90)}); }}; v += l{i}({e(1)}); v ^= l{i}((unsigned char)(v & 63u)); }}'
    if k == 'slambda': return f'{{ static auto l{i} = [](unsigned x) {{ return x * {self.const()} + 1u; }}; v += l{i}({e(1)}); }}'
    if k == 'function': return f'{{ std::function<unsigned(unsigned)> f{i} = [c = {e(1)}](unsigned x) {{ return x ^ c ^ {self.const()}; }}; if (v & 1u) f{i} = [](unsigned x) {{ return x + {self.const()}; }}; v += f{i}({e(1)}); }}'
    if k == 'vector': return f'{{ std::vector<unsigned> w{i}{{{e(1)}, {e(1)}, {e(1)}}}; w{i}.push_back({e(1)}); for (unsigned x : w{i}) v = v * 31u + x; }}'
    if k == 'initlist': return f'for (unsigned x : {{{e(1)}, {e(1)}, {self.const()}}}) v = v * 17u + x;'
    if k == 'sort': return f'{{ std::array<unsigned, 5> w{i}{{{e(1)}, {e(1)}, v, 7u, {self.const()}}}; std::sort(w{i}.begin(), w{i}.end(), [](unsigned x, unsigned y) {{ return (x ^ {self.const()}) < (y ^ {self.const()}) || false; }}); v += w{i}[{r.randrange(5)}]; }}' if False else f'{{ std::array<unsigned, 5> w{i}{{{e(1)}, {e(1)}, v, 7u, {self.const()}}}; std::sort(w{i}.begin(), w{i}.end(), std::{r.choice(["less", "greater"])}<unsigned>()); v += w{i}[{r.randrange(5)}]; }}'
    word = ''.join(r.choice('abcxyz %{}"\\')  if r.random() < .3 else r.choice('abcdefgh') for _ in range(r.randrange(1, 40)))
    lit = json.dumps(word)
    if k == 'string': return f'{{ std::string s{i} = {lit}; s{i} += std::to_string({e(1)}); for (char c : s{i}) v = v * 33u + (unsigned char)c; }}'
    if k == 'cstrings': return f'{{ const char *s{i}[] = {{{lit}, "q{r.randrange(100)}", "zz"}}; for (const char *p = s{i}[v % 3u]; *p; p++) v = v * 13u + (unsigned char)*p; }}'
    if k == 'bind': return f'{{ auto [p{i}, q{i}] = std::pair<unsigned, unsigned long long>{{{e(1)}, {e(1)}}}; v += p{i} ^ (unsigned)(q{i} * 3u); }}'
    if k == 'bindmap': return f'{{ std::map<unsigned, unsigned> m{i}{{{{{e(1)}, 1u}}, {{{self.const()}, {e(1)}}}}}; for (auto &[p, q] : m{i}) v = v * 7u + p + q; }}'
    T = r.choice(['unsigned', 'unsigned long long', 'unsigned char', 'unsigned short', 'unsigned long'])
    if k == 'tmpl': return f'v += (unsigned)tmix<unsigned long long>({e(1)}, {e(1)});' if T != 'unsigned' and r.random() < .5 else f'v ^= tmix({e(1)}, {e(1)});'
    if k == 'tbox': return f'v += TBox<{T}, {r.randrange(1, 12)}>({e(1)}).sum();'
    if k == 'tapply': return f'v ^= tapply([&](unsigned x) {{ return x * {self.const()} + v; }}, {e(1)});'
    if k == 'tcount': return f'v += tcount<{r.randrange(6)}>();'
    if k == 'inl': return r.choice([f'v += icount({e(1)});', f'v ^= imix({e(1)}, {e(1)});'])
    if k == 'longdouble': return f'{{ long double d{i} = (long double)({e(1)} & 4095u); d{i} = d{i} * {r.randrange(1, 40)}.25L + {r.randrange(9)}.5L; double f{i} = (double)(v & 1023u) / 4.0; v += (unsigned)d{i} + (unsigned)(f{i} * {r.randrange(1, 9)}.0); }}'
    if k == 'vsum': return f'v += vsum({r.choice(["3", "2"])}, {e(1)}, {e(1)}, {e(1)});'
    if k == 'big': return f'{{ Big b{i} = mkbig({e(1)}, (long double)(v & 255u) + 0.5L); b{i}.a[{r.randrange(20)}] ^= {e(1)}; v ^= usebig(b{i}); }}'
    if k == 'bits': return f'{{ Bits b{i}{{}}; b{i}.x = {e(1)} & 7u; b{i}.y = {e(1)} & 2047u; b{i}.z = {r.randrange(-32, 32)}; b{i}.w = {e(1)}; v += b{i}.x + b{i}.y * 3u + (unsigned)b{i}.z + (unsigned)b{i}.w; }}'
    if k == 'try':
      t = r.choice([('Err{%s}' % e(1), 'const Err &x', 'x.code'), ('ErrA(%s)' % e(1), 'const Err &x', 'x.code * 3u'), ('ErrB(%s)' % e(1), 'const std::exception &x', '(unsigned)strlen(x.what())'),
                    ('ErrB(%s)' % e(1), 'const ErrB &x', 'x.code'), ('%s' % self.const(), 'unsigned x', 'x')])
      return f'try {{ {inner()} if ((v & 3u) != {r.randrange(4)}u) throw {t[0]}; v += 5u; }} catch ({t[1]}) {{ v ^= {t[2]}; }}'
    if k == 'trynest': return f'try {{ Trace t{i}(v, {r.randrange(99)}u); try {{ if (v & 1u) throw ErrA({e(1)}); throw ErrB({e(1)}); }} catch (const Err &x) {{ v += x.code; throw; }} }} catch (const ErrA &x) {{ v ^= x.code + 1u; }} catch (...) {{ v += {self.const()}; }}'
    if k == 'table': return f'{{ static const unsigned tb{i}[4] = {{{self.const()}, {self.const()}, {self.const()}, {self.const()}}}; v += tb{i}[{e(1)} & 3u]; }}'
    if k == 'cexpr': return f'{{ static constexpr unsigned ce{i} = {self.const()}; const unsigned &rf{i} = ce{i}; v ^= rf{i}; }}'
    if k == 'state': return f'{{ static unsigned st{i} = 0, se{i} = 0; if (se{i} != g_epoch) {{ se{i} = g_epoch; st{i} = {self.const()}; }} st{i} = st{i} * 3u + {e(1)}; v += st{i}; }}'
    if k == 'tls': return f'{{ thread_local unsigned st{i} = 0, se{i} = 0; if (se{i} != g_epoch) {{ se{i} = g_epoch; st{i} = {self.const()}; }} st{i} += {e(1)}; v += st{i}; }}'
    if k == 'localstruct': return f'{{ struct L{i} {{ unsigned p, q; unsigned get() const {{ return p * {self.const()} + q; }} }}; L{i} x{{{e(1)}, {e(1)}}}; v += x.get(); std::vector<L{i}> xs{{x, x}}; v ^= xs[1].get(); }}'
    if k == 'localvirt': return f'{{ struct B{i} {{ virtual ~B{i}() {{}} virtual unsigned f(unsigned x) {{ return x; }} }}; struct D{i} : B{i} {{ unsigned f(unsigned x) override {{ return x ^ {self.const()}; }} }}; D{i} d; B{i} *p = &d; v += p->f({e(1)}); }}'
    if k == 'trace': return f'out(" %u", v & 0xffffu);'
    if k == 'raii': return f'{{ Trace t{i}(v, {r.randrange(99)}u); v += {e(1)}; }}'
    if k == 'line': return r.choice(['v += __LINE__;', 'LOG_LINE(v);', 'v += CHECKED(v);'])
    if k == 'func': return 'v += (unsigned)strlen(__func__);'
    if k == 'thread': return f'{{ unsigned r{i} = 0; std::thread t{i}([&r{i}, x = {e(1)}] {{ r{i} = x * {self.const()}; }}); t{i}.join(); v ^= r{i}; }}'
    if k == 'variant': return f'{{ std::variant<unsigned, std::string> x{i}; if (v & 1u) x{i} = std::string({lit}); else x{i} = {e(1)}; v += std::visit([](const auto &x) {{ if constexpr (std::is_same_v<std::decay_t<decltype(x)>, unsigned>) return x + 1u; else return (unsigned)x.size(); }}, x{i}); }}'
    if k == 'optional': return f'{{ std::optional<unsigned> o{i}; if (v & 2u) o{i} = {e(1)}; v += o{i}.value_or({self.const()}); }}'
    if k == 'ptr': return f'{{ auto p{i} = std::make_unique<unsigned>({e(1)}); auto q{i} = std::make_shared<Bits>(); q{i}->y = *p{i} & 1023u; v += *p{i} ^ q{i}->y; }}'
    if k == 'dtor_static': return f'{{ static std::string names{i}[2] = {{"n{r.randrange(100)}", "some longer text {i} that is on the heap"}}; v += (unsigned)names{i}[1].size(); }}'
    if k == 'goto': return f'{{ unsigned g{i} = 0; again{i}: v = v * 3u + g{i}; if (++g{i} < {r.randrange(1, 4)}u) goto again{i}; }}'
    if k in ('call', 'sfn', 'overload', 'memfn'):
      options = [c for c in self.callable if c[0] < level and (c[1] is None or (c[1] == path and (self.above is None or c[4] in self.above))) and (k != 'overload' or 'ov' in c[2]) and (k != 'memfn' or 'Obj' in c[2])]
      if k != 'sfn' and options: return f'v {r.choice(["+=", "^="])} {r.choice(options)[2].format(e(1), e(1))};'
      free = [c for c in options if c[3]]
      if k == 'sfn' and free: return f'{{ unsigned (*p{i})(unsigned, unsigned) = {r.choice(free)[3]}; std::function<unsigned(unsigned, unsigned)> g{i} = p{i}; v ^= g{i}({e(1)}, {e(1)}); }}'
    return f'v = v * 3u + {e(1)};'

  def body(self, vars, path, level, n=None):
    return [self.stmt(vars, path, level) for _ in range(n or self.r.randrange(1, 5))]

  # -- Pieces of programs.
  def free(self, path, static=False, ns=None, name=None):
    r, i = self.r, self.id()
    level = r.randrange(0, 5)
    name = name or f'fn{i}'
    vars = ['a', 'b', 'v']
    head = f'{"static " if static else ""}unsigned {name}(unsigned a, unsigned b)'
    f = Fn(head, self.body(vars, path, level), level, vars, name=name)
    f.start = 'unsigned v = a * 2654435761u + b;'
    self.files[path].append(f)
    if ns == '': full = name
    elif ns: full = f'{ns}::{name}'
    else: full = name
    if not static and ns is None: self.decls.append(f'unsigned {name}(unsigned a, unsigned b = {r.randrange(50)}u);')
    local = path if static or ns is not None else None
    if ns is None and not static and r.random() < .3: self.callable.append((level + 1, None, name + '({0})', name))
    self.callable.append((level + 1, local, full + '({0}, {1})', full, name))
    return f

  def case(self, path, name, call, lives=False):
    """Something the workload runs every time."""
    run = ''
    if lives and self.lives < 60:
      self.lives += 1
      run = f' LIVES({self.lives})'
    self.files[path].append(f'static Reg reg_{name}("{name}", [] {{ out(" %u", {call}); }});\n')

  def root(self, path):
    """An editable function that's called straight from a case, and counts that."""
    i = self.id()
    level = 5
    f = Fn(f'unsigned root{i}(unsigned a, unsigned b)', self.body(['a', 'b', 'v'], path, level, self.r.randrange(2, 6)), level, ['a', 'b', 'v'], name=f'root{i}')
    if self.lives < 60:
      self.lives += 1
      f.start += f'\nLIVES({self.lives})'
    self.files[path].append(f)
    self.case(path, f'root{i}', f'root{i}({self.r.randrange(1000)}u, {self.r.randrange(1000)}u)')

  def classes(self, path):
    r, i = self.r, self.id()
    level = r.randrange(1, 4)
    virt = r.choice(['', 'virtual '])
    fields = f'  unsigned m{i} = {r.randrange(99)}u;\n'
    self.decls.append(f'''struct Base{i} {{
  unsigned base{i} = {r.randrange(100)}u;
  Base{i}(unsigned in);
  virtual ~Base{i}();
  virtual unsigned f(unsigned a, unsigned b);
  virtual unsigned g(unsigned a, unsigned b) const;
}};
struct Left{i} : {virt}Base{i} {{ unsigned left{i} = 3; Left{i}(unsigned in); unsigned f(unsigned a, unsigned b) override; }};
struct Right{i} : {virt}Base{i} {{ unsigned right{i} = 4; Right{i}(unsigned in); ~Right{i}() override; virtual unsigned h(unsigned a, unsigned b); }};
struct Obj{i} : Left{i}, Right{i} {{
{fields}  Obj{i}(unsigned in);
  ~Obj{i}() override;
  unsigned f(unsigned a, unsigned b) override;
  unsigned h(unsigned a, unsigned b) override;
  unsigned own(unsigned a, unsigned b);
  static unsigned make(unsigned a, unsigned b);
}};
extern unsigned log{i};''')
    F = self.files[path]
    F.append(f'unsigned log{i};\n')
    def method(cls, name, vars, const='', stat=False):
      vs = ['a', 'b', 'v'] + vars
      F.append(Fn(f'unsigned {cls}::{name}(unsigned a, unsigned b){const}', self.body(vs, path, level), level, vs, name=f'{cls}::{name}', kind='method'))
    def special(head, vars, init=''):
      saved, self.avoid = self.avoid, self.avoid | IMPURE # an object is made in the first epoch only
      F.append(Fn(head, self.body(vars + ['v'], path, 0, r.randrange(1, 3)), 0, vars + ['v'], start=f'unsigned v = log{i};', end=f'log{i} = v;', name=head, kind='ctor'))
      self.avoid = saved
    special(f'Base{i}::Base{i}(unsigned in)', ['in', f'base{i}'])
    special(f'Base{i}::~Base{i}()', [f'base{i}'])
    special(f'Left{i}::Left{i}(unsigned in) : Base{i}(in + 1)', ['in', f'left{i}'])
    special(f'Right{i}::Right{i}(unsigned in) : Base{i}(in + 2), right{i}{{in}}', ['in', f'right{i}'])
    special(f'Right{i}::~Right{i}()', [f'right{i}'])
    vb = f'Base{i}(in), ' if virt else ''
    special(f'Obj{i}::Obj{i}(unsigned in) : {vb}Left{i}(in), Right{i}(in), m{i}{{in}}', ['in', f'm{i}'])
    special(f'Obj{i}::~Obj{i}()', [f'm{i}'])
    method(f'Base{i}', 'f', [f'base{i}'])
    method(f'Base{i}', 'g', [f'base{i}'], ' const')
    method(f'Left{i}', 'f', [f'left{i}'])
    method(f'Right{i}', 'h', [f'right{i}'])
    method(f'Obj{i}', 'f', [f'm{i}'])
    method(f'Obj{i}', 'h', [f'm{i}'])
    method(f'Obj{i}', 'own', [f'm{i}', f'right{i}'])
    F.append(Fn(f'unsigned Obj{i}::make(unsigned a, unsigned b)', self.body(['a', 'b', 'v'], path, level, 1), level, ['a', 'b', 'v'], name=f'Obj{i}::make',
                start=f'log{i} = 0; unsigned v = 0;\n{{ Obj{i} o(a); Left{i} *l = &o; Right{i} *r = &o; v = l->f(a, b); v = v * 3 + r->h(b, a); v = v * 3 + r->g(a, a); v ^= o.own(v, b); }}\n'
                      f'{{ std::unique_ptr<Right{i}> p = std::make_unique<Obj{i}>(b); auto pm = &Right{i}::h; v += (p.get()->*pm)(a, b); }}', end=f'return v * 7 + log{i};', kind='method'))
    self.callable.append((level + 1, None, f'Obj{i}::make({{0}}, {{1}})', f'&Obj{i}::make'))
    # An object from before the edits, whose vtable and members have to go on working.
    self.case(path, f'obj{i}', f'[] {{ static Obj{i} *held = new Obj{i}(5); held->m{i} = 77; held->left{i} = 1; held->right{i} = 2; unsigned x = held->f(1, 2); x = x * 3 + held->h(3, 4); Right{i} *r = held; return x * 5 + r->h(5, 6) + r->g(1, 1) + Obj{i}::make(x, 9); }}()')

  def overloads(self, path):
    r, i = self.r, self.id()
    level = r.randrange(0, 3)
    F = self.files[path]
    for T in ['unsigned', 'long long', 'double', 'const char *']:
      star = '' if T.endswith('*') else ' '
      start = 'unsigned v = (unsigned)strlen(a) + b;' if T.endswith('*') else 'unsigned v = (unsigned)a + b * 3u;'
      f = Fn(f'unsigned ov{i}({T}{star}a, unsigned b)', self.body(['b', 'v'], path, level, r.randrange(1, 3)), level, ['b', 'v'], start=start, name=f'ov{i}', kind='overload')
      F.append(f)
      self.decls.append(f'unsigned ov{i}({T}{star}a, unsigned b = {r.randrange(9)}u);')
    for call in [f'ov{i}({{0}}, {{1}})', f'ov{i}((long long){{0}}, {{1}})', f'ov{i}((double)({{0}} & 1023u))', f'ov{i}("lit", {{0}})']:
      self.callable.append((level + 1, None, call, None))

  def held(self, path):
    """Pointers, std::functions and closures from before the edits."""
    r, i = self.r, self.id()
    f = self.free(path, static=r.random() < .5)
    level = 4
    self.files[path].append(f'''static unsigned (*held_fp{i})(unsigned, unsigned);
static std::function<unsigned(unsigned, unsigned)> held_fn{i};
static std::vector<std::function<unsigned(unsigned)>> held_cl{i};
static unsigned UseHeld{i}()
{{
  if (!held_fp{i}) {{
    held_fp{i} = {f.name};
    held_fn{i} = {f.name};
    for (unsigned k = 0; k < 3; k++) held_cl{i}.push_back([k](unsigned x) {{ return {f.name}(x, k); }});
  }}
  unsigned v = held_fp{i}(1, 2) + held_fn{i}(3, 4) * 3;
  for (auto &c : held_cl{i}) v = v * 5 + c(v);
  return v;
}}
''')
    self.case(path, f'held{i}', f'UseHeld{i}()')

  def declared(self, path):
    """Macros, constants, types, templates and the like, and a function that uses them."""
    r, i = self.r, self.id()
    c = lambda: r.randrange(1, 60)
    kinds = {
      'macro': (f'#define M{i} @u\n', f'v += M{i} * a;'),
      'macro_fn': (f'#define MF{i}(x) ((x) * @u + 1u)\n', f'v ^= MF{i}(b);'),
      'const': (f'static const unsigned cs{i} = @u;\n', f'v += cs{i} ^ b;'),
      'constexpr': (f'constexpr unsigned ck{i} = @u;\n', f'{{ unsigned w[ck{i} + 1u] = {{a, b}}; v += w[0] + (unsigned)sizeof w; }}'),
      'const_table': (f'static const unsigned ct{i}[] = {{1u, @u, 3u}};\n', f'for (unsigned x : ct{i}) v = v * 3u + x;'),
      'enum': (f'enum E{i} {{ E{i}A = 1, E{i}B = @ }};\n', f'v += (unsigned)E{i}B;'),
      'in_class': (f'struct In{i} {{\n  unsigned n = 3u;\n  unsigned get(unsigned x) const {{ return x * @u + n; }}\n  virtual unsigned vget(unsigned x) {{ return x ^ @u; }}\n}};\nstatic In{i} in{i};\n', f'{{ In{i} *p = &in{i}; v += in{i}.get(a) ^ p->vget(b); }}'),
      'field': (f'struct Fd{i} {{ unsigned p[@ % 5 + 1] = {{1u}}; unsigned q = 9u; }};\nstatic Fd{i} fd{i};\n', f'v += fd{i}.q * 5u + (unsigned)sizeof(Fd{i});'),
      'template': (f'template <class T> T tf{i}(T a, unsigned b) {{ return (T)(a * (T)@ + (T)b); }}\n', f'v += tf{i}<unsigned>(a, b) ^ (unsigned)tf{i}<unsigned long long>(b, a);'),
      'template_class': (f'template <class T> struct Tc{i} {{ T v; T get() const {{ return v + (T)@; }} static unsigned next() {{ static unsigned n = 0, e = 0; if (e != g_epoch) {{ e = g_epoch; n = 0; }} return n += @u; }} }};\n', f'v += Tc{i}<unsigned>{{a}}.get() ^ Tc{i}<unsigned>::next();'),
      'inline': (f'static inline unsigned il{i}(unsigned x) {{ return x * @u + 7u; }}\n', f'v ^= il{i}(a + b);'),
      'lambda_outside': (f'static auto nl{i} = [](unsigned x) {{ return x * @u + 1u; }};\n', f'v += nl{i}(b);'),
      'function_outside': (f'static std::function<unsigned(unsigned)> nf{i} = [](unsigned x) {{ return x * @u + 1u; }};\n', f'v += nf{i}(b);'),
      'dynamic': (f'static unsigned mk{i}() {{ return @u; }}\nstatic const unsigned dy{i} = mk{i}();\n', f'v += dy{i};'),
      'default_arg': (f'static unsigned da{i}(unsigned x, unsigned y = @u) {{ return x * 3u + y; }}\n', f'v += da{i}(a);'),
      'concept': (f'template <class T> concept Cn{i} = sizeof(T) > @ % 8;\n', f'if constexpr (Cn{i}<unsigned>) v += 3u; else v ^= 9u;'),
    }
    picked = r.sample([k for k in kinds if k not in self.avoid], r.randrange(2, 5))
    for k in picked: self.files[path].append(Tweak(k, kinds[k][0], c()))
    if 'header_tweak' not in self.avoid and r.random() < .5:
      k = r.choice(['inline', 'constexpr', 'template', 'macro'])
      form, use = kinds[k]
      form = form.replace('static inline', 'inline')
      form, use = [re.sub(r'\b(il|ck|tf|M)(\d+)', r'h\1\2', t) for t in (form, use)]
      self.decls.append(Tweak('header_' + k, form.rstrip('\n'), c()))
      picked.append((None, use))
    uses = [kinds[k][1] if isinstance(k, str) else k[1] for k in picked]
    f = Fn(f'unsigned dcl{i}(unsigned a, unsigned b)', uses + self.body(['a', 'b', 'v'], path, 1, 1), 1, ['a', 'b', 'v'], name=f'dcl{i}')
    self.files[path].append(f)
    # What was made from them before the edits goes on being used.
    self.files[path].append(f'static unsigned UseDcl{i}()\n{{\n  static unsigned (*held)(unsigned, unsigned) = dcl{i};\n  return held(3u, 4u) * 3u + dcl{i}(5u, 6u);\n}}\n')
    self.case(path, f'dcl{i}', f'UseDcl{i}()')

  def coroutine(self, path):
    r, i = self.r, self.id()
    vars = ['a', 'b', 'v']
    f = Fn(f'Gen gen{i}(unsigned a, unsigned b)', self.body(vars, path, 0, r.randrange(1, 3)), 0, vars, start=f'unsigned v = a;\nfor (unsigned n{i} = 0; n{i} < 3 + (b & 3u); n{i}++) {{ co_yield v; v = v * 5u + n{i}; }}', end='co_yield v;\nco_yield v ^ 1u;', name=f'gen{i}', kind='coro')
    self.files[path].append(f)
    self.case(path, f'coro{i}', f'[] {{ unsigned v = 0; Gen g = gen{i}(3, 4); while (g.next()) v = v * 3 + g.value(); return v; }}()')

  def held_coroutine(self, path):
    """One that is suspended while its function is replaced: whatever version goes on, its locals have to be its own."""
    r, i = self.r, self.id()
    vars = ['a', 'v']
    saved, self.avoid = self.avoid, self.avoid | IMPURE
    f = Fn(f'Gen hgen{i}(unsigned a)', self.body(vars, path, 0, r.randrange(1, 3)), 0, vars, start='unsigned v = a;\nunsigned canary = 0x5a5a0000u + a;\nstd::string text = "a string long enough to be on the heap";',
           end='for (;;) {\n  v = v * 3u + 1u;\n  co_yield (v & ~7u) | (canary == 0x5a5a0000u + a && text.size() == 38 ? 3u : 1u);\n}', name=f'hgen{i}', kind='held_coro')
    self.avoid = saved
    self.files[path].append(f)
    self.files[path].append(f'''static unsigned UseGen{i}()
{{
  static std::vector<Gen> gens;
  unsigned bad = 0;
  gens.push_back(hgen{i}(7));
  for (Gen &g : gens) {{ if (!g.next() || (g.value() & 7u) != 3u) bad++; }}
  if (gens.size() > 4) gens.erase(gens.begin());
  return bad;
}}
''')
    self.case(path, f'hcoro{i}', f'UseGen{i}()')

  def tls(self, path):
    r, i = self.r, self.id()
    level = 1
    kind = r.choice(['static ', 'extern '])
    self.files[path].append(f'static unsigned init{i}() {{ return {r.randrange(1000)}u; }}\n')
    if kind == 'extern ': self.decls.append(f'extern thread_local unsigned tl{i};\nextern thread_local unsigned td{i};')
    p = 'static ' if kind == 'static ' else ''
    self.files[path].append(f'{p}thread_local unsigned tl{i} = {r.randrange(100)}u;\n')
    self.files[path].append(f'{p}thread_local unsigned td{i} = init{i}();\n')
    vars = ['a', 'b', 'v', f'tl{i}', f'td{i}']
    f = Fn(f'{p}unsigned tlf{i}(unsigned a, unsigned b)', self.body(vars, path, level, 2), level, vars, start=f'unsigned v = a + b;\ntl{i} += a; td{i} ^= b;', end=f'return v + tl{i} * 3u + td{i};', name=f'tlf{i}')
    self.files[path].append(f)
    if not p:
      self.decls.append(f'unsigned tlf{i}(unsigned a, unsigned b);')
      self.reads_tls = getattr(self, 'reads_tls', []) + [(f'tl{i}', f'td{i}')]
    self.case(path, f'tls{i}', f'[] {{ unsigned v = 0; std::thread t([&] {{ v = tlf{i}(1, 2); v = v * 3 + tlf{i}(3, 4); }}); t.join(); return v; }}()')

  def hammer(self, path):
    """A function that threads never stop calling. Every version of it returns 3 modulo 8."""
    r, i = self.r, self.id()
    avoid, self.avoid = self.avoid, self.avoid | IMPURE
    f = Fn(f'unsigned hot{i}(unsigned a, unsigned b)', self.body(['a', 'b', 'v'], path, 0, 2), 0, ['a', 'b', 'v'], end='return (v & ~7u) | 3u;', name=f'hot{i}', kind='hot')
    self.avoid = avoid
    self.files[path].append(f)
    self.files[path].append(f'''static std::atomic<unsigned> bad{i}, ran{i};
static void Hammer{i}(unsigned seed)
{{
  for (unsigned n = seed;; n++) {{
    if ((hot{i}(n, seed) & 7u) != 3u) bad{i}++;
    ran{i}++;
    if (n % 128 == 0) std::this_thread::sleep_for(std::chrono::microseconds(500));
  }}
}}
static unsigned UseHot{i}()
{{
  static bool started = false;
  if (!started) {{
    started = true;
    for (unsigned k = 0; k < 2; k++) std::thread(Hammer{i}, k).detach();
  }}
  unsigned before = ran{i};
  while (ran{i} == before) std::this_thread::yield();
  return hot{i}(1, 2) ^ (bad{i} * 1000u);
}}
''')
    self.case(path, f'hot{i}', f'UseHot{i}()')

  def thrower(self, path, other):
    r, i = self.r, self.id()
    vars = ['a', 'b', 'v']
    f = Fn(f'unsigned thr{i}(unsigned a, unsigned b)', self.body(vars, path, 1, 2), 1, vars, start=f'unsigned v = a + b;\nstd::string keep = "unwinds through this string, on the heap";\nif ((a & 3u) == 0) throw Err{{a}};\nif ((a & 3u) == 1) throw ErrB(b);\nif ((a & 3u) == 2) throw a + b;', name=f'thr{i}')
    self.decls.append(f'unsigned thr{i}(unsigned a, unsigned b);\nunsigned cat{i}(unsigned a, unsigned b);')
    g = Fn(f'unsigned cat{i}(unsigned a, unsigned b)', self.body(vars, other, 2, 2), 2, vars,
           start=f'unsigned v = 0;\nfor (unsigned k = 0; k < 4; k++) {{\n  try {{ Trace t(v, k); v += thr{i}(a + k, b); }}\n  catch (const Err &x) {{ v = v * 3u + x.code; }}\n  catch (const std::exception &x) {{ v = v * 5u + (unsigned)strlen(x.what()); }}\n  catch (unsigned x) {{ v = v * 7u + x; }}\n}}', name=f'cat{i}')
    self.files[path].append(f)
    self.files[other].append(g)
    self.case(other, f'catch{i}', f'cat{i}(4, 9)')

  def make(self):
    r = self.r
    layout = [['a.cpp', 'b.cpp'], ['a.cpp', 'dir1/util.cpp', 'dir2/util.cpp'], ['unity.cpp', 'x.cpp'], ['a.cpp', 'unity.cpp', 'dir1/util.cpp', 'dir2/util.cpp']][r.randrange(4)]
    self.tus = ['rt.cpp', 'lib.cpp', *layout]
    parts = []
    for path in layout:
      if path == 'unity.cpp': parts += ['parts/p1.cpp', 'parts/p2.cpp']
      else: parts.append(path)
    self.unity = 'unity.cpp' in layout
    for p in parts: self.files[p] = [('#include "prog.hpp"\n' if '/' not in p or 'parts' in p else '#include "../prog.hpp"\n')]
    self.parts = parts
    for p in parts:
      F = self.files[p]
      if r.random() < .4: F.append('// some file ' + p + '\n\n')
      short = 'q' + str(parts.index(p))
      in_unity = p.startswith('parts/')
      # The same names in every file (a unit, for the unity one).
      if not in_unity or p == 'parts/p1.cpp':
        for name in ['helper', 'calc'][:r.randrange(1, 3)]: self.free(p, static=True, name=name)
        F.append('namespace {\n')
        self.free(p, ns='', name='hidden')
        F.append(f'struct Local {{ unsigned v; unsigned twice(unsigned x); }};\n')
        F.append(Fn('unsigned Local::twice(unsigned x)', ['v += x * 2u;'], 0, ['x', 'v'], start='', name='Local::twice', kind='method'))
        F.append('}\n')
        self.case(p, f'local{short}', 'Local{3u}.twice(4u)')
      F.append(f'namespace {short} {{ namespace deep {{\n')
      self.free(p, ns=f'{short}::deep')
      F.append('} }\n')
      for _ in range(r.randrange(1, 4)): self.free(p, static=r.random() < .3)
      for piece in r.sample(['classes', 'overloads', 'held', 'coroutine', 'held_coroutine', 'tls', 'hammer', 'thrower'], r.randrange(1, 4)):
        if piece in self.avoid: continue
        self.tags.append(piece)
        if piece == 'thrower': self.thrower(p, r.choice(parts))
        else: getattr(self, piece)(p)
      if 'declared' not in self.avoid: self.declared(p)
      for _ in range(r.randrange(1, 3)): self.root(p)

  # -- As text.
  def texts(self, files=None):
    files = files or self.files
    all = {'std.hpp': STD_HPP, 'rt.hpp': RT_HPP, 'rt.cpp': RT_CPP, 'lib.cpp': LIB_CPP, 'prog.hpp': PROG_HPP + '\n'.join(d if isinstance(d, str) else d.text() for d in self.decls) + '\n'}
    all.pop('std.hpp')
    for path, chunks in files.items(): all[path] = self.text_of(chunks)
    if self.unity: all['unity.cpp'] = '#include "parts/p1.cpp"\n#include "parts/p2.cpp"\n'
    return all

  @staticmethod
  def text_of(chunks): return '\n'.join(c if isinstance(c, str) else c.text() for c in chunks)

  # -- Edits: each changes the files and returns a tag, or None.
  def edit_outside(self, kind):
    """Edits that aren't of one function's body."""
    r = self.r
    path = self.focus if self.focus in self.files and r.random() < .85 else r.choice(self.parts)
    chunks = self.files[path] = list(self.files[path])
    if kind == 'header_tweak':
      at = [i for i, d in enumerate(self.decls) if isinstance(d, Tweak)]
      if not at: return None
      self.decls = list(self.decls)
      i = r.choice(at)
      t = self.decls[i] = self.decls[i].clone()
      t.value += r.randrange(1, 5)
      return 'tweak:' + t.kind
    if kind == 'tweak':
      at = [i for i, c in enumerate(chunks) if isinstance(c, Tweak)]
      if not at: return None
      i = r.choice(at)
      t = chunks[i] = chunks[i].clone()
      t.value += r.randrange(1, 5)
      return 'tweak:' + t.kind
    at = [i for i, c in enumerate(chunks) if isinstance(c, Fn) and c.kind in ('free', 'overload')]
    if not at: return None
    i = r.choice(at)
    f = chunks[i]
    if kind == 'remove': del chunks[i]
    elif kind == 'move':
      del chunks[i]
      # Not into the middle of a namespace it wasn't in.
      depth = lambda k: sum(c.count('{') - c.count('}') for c in chunks[:k] if isinstance(c, str) and re.match(r'(namespace|\})', c))
      places = [k for k in range(1, len(chunks) + 1) if depth(k) == depth(i) and (depth(i) == 0 or abs(k - i) < 2)]
      chunks.insert(r.choice(places), f)
    elif kind == 'signature' and f.kind == 'free' and 'unsigned b)' in f.head:
      f = chunks[i] = f.clone()
      f.head = f.head.replace('unsigned b)', r.choice(['unsigned b, unsigned = 1u)', 'const unsigned b)', 'unsigned b) noexcept(false)']))
    elif kind == 'new_global':
      n = self.id()
      chunks.insert(i, r.choice([f'static unsigned ng{n} = {r.randrange(99)}u;\n', f'static const unsigned ng{n} = {r.randrange(99)}u;\n', f'static const std::string ns{n} = "made by a constructor {n}";\nstatic unsigned ng{n} = 5u;\n', f'struct Nt{n} {{ unsigned a = {r.randrange(99)}u; unsigned get() const {{ return a; }} }};\nstatic Nt{n} nt{n};\n#define ng{n} nt{n}.get()\n']))
      f = chunks[i + 1] = f.clone()
      f.stmts.append(f'v += ng{n} * 3u;')
    else: return None
    return kind + ':' + f.kind

  def functions(self): return [(p, i) for p, chunks in self.files.items() for i, c in enumerate(chunks) if isinstance(c, Fn)]

  def edit(self, kind):
    r = self.r
    if kind in ('tweak', 'header_tweak', 'remove', 'move', 'signature', 'new_global'): return self.edit_outside(kind)
    near = [(p, i) for p, i in self.functions() if p == self.focus]
    everywhere = self.functions()
    path, at = r.choice(near if near and r.random() < .85 else everywhere)
    if kind in ('new_fn', 'move'): 
      free = [(p, i) for p, i in self.functions() if self.files[p][i].kind == 'free' and p == path] or [(p, i) for p, i in self.functions() if self.files[p][i].kind == 'free']
      path, at = r.choice(free)
    chunks = self.files[path] = list(self.files[path])
    f = chunks[at] = chunks[at].clone()
    self.above = {c.name for c in chunks[:at] if isinstance(c, Fn)}
    saved = self.avoid
    if f.kind in ('hot', 'held_coro', 'ctor'): self.avoid = self.avoid | IMPURE
    if f.level == 0 or f.kind == 'coro': level = 0
    else: level = f.level
    try:
      if kind == 'replace' and f.stmts: f.stmts[r.randrange(len(f.stmts))] = self.stmt(f.vars, path, level)
      elif kind == 'insert': f.stmts.insert(r.randrange(len(f.stmts) + 1), self.stmt(f.vars, path, level))
      elif kind == 'delete' and f.stmts: del f.stmts[r.randrange(len(f.stmts))]
      elif kind == 'body': f.stmts = self.body(f.vars, path, level)
      elif kind == 'constant' and f.stmts:
        j = r.randrange(len(f.stmts))
        numbers = list(re.finditer(r'\b\d+u\b', f.stmts[j]))
        if not numbers: return None
        m = r.choice(numbers)
        new = str(int(m.group()[:-1]) + r.randrange(1, 3)) + 'u'
        if int(new[:-1]) >= 1 << 32 or re.search(r'[&%] $', f.stmts[j][:m.start()]) or 'Bits' in f.stmts[j]: return None
        f.stmts[j] = f.stmts[j][:m.start()] + new + f.stmts[j][m.end():]
      elif kind == 'lines':
        f.gap = r.choice(['\n\n\n', '// a comment { ( "\n', '/* two\n lines } */\n', '']) 
        f.stmts.insert(0, 'v ^= ' + self.const() + ';')
      elif kind == 'gap': f.gap += r.choice(['\n\n', '// moved down\n', '/* } */ '])
      elif kind == 'indent': f.stmts = [s + ' // note' for s in f.stmts]
      elif kind == 'new_fn':
        i = self.id()
        g = Fn(f'{"static " if r.random() < .6 else ""}unsigned added{i}(unsigned a, unsigned b)', self.body(['a', 'b', 'v'], path, level, 2), level, ['a', 'b', 'v'], name=f'added{i}')
        g.pre = ''
        f.stmts.append(f'v += added{i}(v, {self.const()});')
        chunks.insert(at, g)
      else: return None
    finally: self.avoid, self.above = saved, None
    return kind + ':' + f.kind



def make_case(seed, avoid, edits):
  rng = random.Random(seed)
  p = Program(rng, avoid)
  texts = p.texts()
  warm = None
  if rng.random() < .5: warm = [t for t in p.tus if t not in ('rt.cpp', 'lib.cpp')][:1]
  case = Case(texts, p.tus, [], notes=f'seed {seed}', warm=warm)
  current = texts
  first = True
  while len(case.steps) < edits:
    if p.focus is None or rng.random() < .2: p.focus = rng.choice(p.parts)
    r = rng.random()
    many = 1 if r < .55 else rng.randrange(2, 5)
    step = {'tags': [], 'writes': [], 'atomic': rng.random() < .3}
    style = rng.choices(['plain', 'rapid', 'broken', 'header', 'refuse'], [72, 14, 7, 4, 3])[0]
    if first and rng.random() < .3: style = 'rapid'; step['at_once'] = True
    first = False
    rounds = rng.randrange(3, 12) if style == 'rapid' else 1
    for _ in range(rounds):
      p.tags = []
      before = p.texts()
      for _ in range(many if style != 'rapid' else 1):
        tag = p.edit(rng.choices(['replace', 'insert', 'delete', 'body', 'constant', 'lines', 'gap', 'indent', 'new_fn', 'tweak', 'header_tweak', 'remove', 'move', 'signature', 'new_global'], [8, 8, 3, 3, 8, 2, 1, 1, 4] + ([0] * 6 if 'outside' in avoid else [8, 1, 1, 2, 1, 2]))[0])
        if tag: step['tags'] += [tag, *p.tags]
      after = p.texts()
      step['writes'] += [[q, after[q]] for q in after if after[q] != before[q]]
    if not step['writes']: continue
    if style == 'rapid': step['gap'] = rng.choice([0, .002, .005, .02, .06])
    if style == 'broken':
      path, text = rng.choice(step['writes'])
      brk = rng.choice([lambda t: t.replace('return v;', 'return v', 1), lambda t: t.replace('unsigned v =', 'unsigned v = nosuch +', 1), lambda t: t.rstrip()[:-1], lambda t: t.replace('v +=', 'v +=+*', 1)])
      if brk(text) != text and brk(text).strip() != text.strip():
        case.steps.append({'tags': ['broken'], 'writes': [[path, brk(text)]], 'bad': True, 'keep': True})
        step['tags'].append('after-broken')
    if style == 'header':
      # A header change that is refused, and then a source that is saved.
      text = p.texts()['prog.hpp']
      new = rng.choice([text.replace('struct Bits {', 'struct Bits { unsigned pad = 0;'), text.replace('0x1234u', '0x4321u'), text.replace('unsigned a[20]; long double d;', 'unsigned a[24] = {}; long double d;')])
      header = {'tags': ['header'], 'writes': [['prog.hpp', new]], 'keep': rng.random() < .5}
    if style == 'refuse':
      path = rng.choice(p.parts)
      text = p.texts()[path]
      case.steps.append({'tags': ['refuse'], 'writes': [[path, text + f'unsigned added_global{len(case.steps)} = 5;\n']], 'expect': 'needs-build'})
    # Refused edits are put back, so what comes next must build on what was accepted: play() decides
    # that, and drops steps that don't build. Whole texts keep each step right by itself.
    if style == 'header':
      # The engine may refuse everything after that, so it comes last.
      case.steps += [header, step]
      break
    case.steps.append(step)
  return case


# ---- Running -----------------------------------------------------------------

def signature(failure):
  why = re.sub(r'`[^`]*`|\d+|/\S+', '#', failure.why)[:60] if failure.kind in ('REFUSAL', 'CRASH') else ''
  return failure.kind + ' ' + why + ' ' + ' '.join(sorted(set(t for t in failure.tags if t not in ('set',))))


def main():
  p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
  p.add_argument('--live', default=os.path.join(ROOT, 'build-live/live/redactor-live'))
  p.add_argument('--work', default=os.path.join(ROOT, 'build-live-work/fuzz'))
  p.add_argument('--found', default=None, help='where failures go (default: WORK/found)')
  p.add_argument('--seed', type=int, default=1)
  p.add_argument('--programs', type=int, default=20)
  p.add_argument('--edits', type=int, default=12, help='rounds of saves per program')
  p.add_argument('--avoid', nargs='*', default=[], help='kinds of statements and pieces to leave out, for bugs already known')
  p.add_argument('--timeout', type=float, default=30, help='seconds the engine may take to answer a save')
  p.add_argument('--shrink-time', type=float, default=240, help='seconds for each failure')
  p.add_argument('--no-shrink', action='store_true')
  p.add_argument('--shrink', action='store_true', help='with --replay')
  p.add_argument('--replay')
  p.add_argument('--cases', nargs='?', const=os.path.join(HERE, 'fuzz_cases'))
  p.add_argument('--max-time', type=float, default=1e9, help='start no other program after this many seconds')
  p.add_argument('--out', help='with --shrink: where the smallest case so far is kept')
  p.add_argument('--only', default='', help='with --cases: names matching this regular expression')
  p.add_argument('--after', default='', help='with --cases: names after this one, to go on where a chunk ended')
  p.add_argument('--self-test', action='store_true')
  p.add_argument('--sanitize', action='store_true', help='no engine: check that the programs of these seeds, first and last version, have no undefined behaviour')
  p.add_argument('--print', type=int, metavar='SEED', help='print the case a seed makes')
  options = p.parse_args()
  if options.print is not None: print(make_case(options.print, options.avoid, options.edits).dump()); return 0
  options.dir = os.path.join(options.work, 'run') # always the same, so objects can be kept between runs; one run at a time
  os.makedirs(options.work, exist_ok=True)
  in_use = open(os.path.join(options.work, 'in-use'), 'w')
  try: fcntl.flock(in_use, fcntl.LOCK_EX | fcntl.LOCK_NB)
  except BlockingIOError: sys.exit(options.work + ' is in use by another fuzz.py')
  os.makedirs(options.dir, exist_ok=True)
  found = options.found or os.path.join(options.work, 'found')
  os.makedirs(found, exist_ok=True)
  options.latency, options.last_only = [], False
  signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
  try:
    # The precompiled header is shared between runs.
    options.builder = Builder(options.work + '/build')
    # The engine may be rebuilt meanwhile, so run a copy, and say which.
    mine = os.path.join(options.work, 'engine')
    os.makedirs(mine, exist_ok=True)
    digest = hashlib.sha256()
    for name in ('redactor-live', 'libredactor_live_agent.so'):
      shutil.copy2(os.path.join(os.path.dirname(options.live), name), os.path.join(mine, name + '.new'))
      os.rename(os.path.join(mine, name + '.new'), os.path.join(mine, name))
      digest.update(open(os.path.join(mine, name), 'rb').read())
    options.live, options.engine = os.path.join(mine, 'redactor-live'), digest.hexdigest()[:12]
    options.fuzz = hashlib.sha256(open(__file__, 'rb').read()).hexdigest()[:12]
    log(f'engine {options.engine}, fuzz.py {options.fuzz}')
    return run(options, found)
  finally:
    shutil.rmtree(options.dir, ignore_errors=True)
    # Oldest objects first, down to 1.5 GB.
    cache = os.path.join(options.work, 'build/cache')
    kept = sorted((os.stat(f).st_mtime, os.stat(f).st_size, f) for f in (os.path.join(cache, n) for n in os.listdir(cache))) if os.path.isdir(cache) else []
    size = sum(k[1] for k in kept)
    for _, bytes, f in kept:
      if size < 1500 << 20: break
      os.unlink(f); size -= bytes


def log(text): print(time.strftime('%H:%M:%S ') + text, flush=True)


def self_test(options):
  """Faults put in without the engine: the program runs one thing and the disk says another."""
  ok = True
  def check(name, good, got):
    nonlocal ok
    ok &= good
    log(f'{"ok  " if good else "BAD "} {name}: {got.kind + ": " + got.why[:200] if isinstance(got, Failure) else str(got)[:300]}')
  case = Case({'rt.hpp': RT_HPP, 'rt.cpp': RT_CPP, 'prog.hpp': PROG_HPP, 'lib.cpp': LIB_CPP}, ['rt.cpp', 'lib.cpp'], [])
  path = 'dir_self.cpp'
  base = '#include "prog.hpp"\nstatic Reg reg_x("zz", [] { extern unsigned zz(); out(" %u", zz()); });\n\nunsigned zz()\n{\n  LIVES(63)\n  return 1u;\n}\n'
  case = Case({**case.files, path: base}, [*case.tus, path], [])
  edited = base.replace('return 1u', 'return 2u')
  step = lambda text, **k: Case(case.files, case.tus, [{'tags': ['self'], 'writes': [[path, text]], **k}])
  check('an edit that works', play(options, step(edited)) is None, play(options, step(edited)))
  # The clean builds are told of another edit than the one the engine sees.
  real = Live.save
  try:
    Live.save = lambda self, p, t, atomic=False: real(self, p, t.replace('return 2u', 'return 3u'), atomic)
    got = play(options, step(edited)); check('the engine is given other code than the clean build', isinstance(got, Failure) and got.kind == 'WRONG', got)
    Live.save = lambda self, p, t, atomic=False: real(self, p, t.replace('LIVES(63)', 'g_lives[63] = 1;'), atomic)
    got = play(options, step(edited)); check('state that starts again', isinstance(got, Failure) and got.kind == 'WRONG' and 'state' in got.why, got)
    Live.save = lambda self, p, t, atomic=False: real(self, p, t, atomic) if p == MARKER else None
    before, options.timeout = options.timeout, 2
    got = play(options, step(edited)); check('a save the engine never sees', isinstance(got, Failure) and got.kind == 'HANG', got)
    options.timeout = before
    Live.save = lambda self, p, t, atomic=False: real(self, p, t.replace('return 2u', 'abort()'), atomic)
    got = play(options, step(edited)); check('a crash', isinstance(got, Failure) and got.kind == 'CRASH', got)
  finally: Live.save = real
  bad = {**case.files, path: base.replace('return 1u', 'unsigned i = 1; return sizeof(__VERSION__) + (__GNUC__ > 4 ? 1u : 0u)')}
  got = play(options, Case(bad, case.tus, [])); check('compilers that disagree are thrown out', isinstance(got, str) and 'disagree' in got, got)
  return 0 if ok else 1


def run(options, found):
  if options.self_test: return self_test(options)
  if options.replay:
    case = Case.load(options.replay)
    notes = []
    counts = collections.Counter()
    result = play(options, case, counts, lambda kind, detail, tags: log(f'{kind}: {detail[:600]}'), notes)
    for n in notes: log('step not valid: ' + n[:1500])
    log(f'{dict(counts)} -> ' + (result if isinstance(result, str) else 'fine' if result is None else f'{result.kind} at step {result.step}: {result.why}'))
    if options.shrink and isinstance(result, Failure):
      small = shrink(options, case, result, options.shrink_time, log)
      if options.out: open(options.out, 'w').write(small.dump())
      else: print(small.dump())
    return 0 if result is None else 1
  if options.cases:
    bad, started = 0, time.monotonic()
    for name in sorted(os.listdir(options.cases)):
      if not name.endswith('.case') or not re.search(options.only, name) or name <= options.after: continue
      if time.monotonic() - started > options.max_time: log(f'stopped before {name}'); break
      counts, details = collections.Counter(), []
      result = play(options, Case.load(os.path.join(options.cases, name)), counts, lambda kind, detail, tags: details.append(kind + ': ' + detail[:150]))
      bad += result is not None
      log(f'{"ok  " if result is None else "FAIL"} {name} {dict(counts)} ' + ('' if result is None else result if isinstance(result, str) else result.kind + ': ' + result.why[:300]) + ' ' + ' | '.join(details))
    log(f'{bad} failed')
    return 1 if bad else 0

  started = time.monotonic()
  results = open(os.path.join(options.work, 'results.jsonl'), 'a')
  if options.sanitize:
    bad = 0
    for seed in range(options.seed, options.seed + options.programs):
      if time.monotonic() - started > options.max_time: log(f'next seed: {seed}'); break
      case = make_case(seed, options.avoid, options.edits)
      last = dict(case.files)
      for s in case.steps:
        if not s.get('bad'): last.update({p: t for p, t in s['writes']})
      for which, files in (('first', case.files), ('last', last)):
        said = options.builder.sanitized(files, case.tus)
        bad += bool(said)
        log(f'seed {seed}, {which} version: ' + (said or 'clean'))
    return 1 if bad else 0
  counts, refusals, seen, kinds = collections.Counter(), collections.Counter(), {}, collections.Counter()
  try:
    for seed in range(options.seed, options.seed + options.programs):
      begin = time.monotonic()
      if begin - started > options.max_time: log(f'next seed: {seed}'); break
      case = make_case(seed, options.avoid, options.edits)
      why_invalid = []
      def refusal(kind, detail, tags):
        refusals[kind + ': ' + re.sub(r'`[^`]*`|\d+|/\S+', '#', detail)[:110]] += 1
        if kind == 'needs-build' and not {'header', 'refuse'} & set(tags):
          key = 'needs ' + re.sub(r'`[^`]*`|\d+|/\S+', '#', detail)[:60]
          if key not in seen: seen[key] = seed; log(f'  first refusal of its kind (seed {seed}): {detail[:300]!r} {sorted(set(tags))}')
      mine = collections.Counter()
      result = play(options, case, mine, refusal, why_invalid)
      counts.update(mine)
      counts['programs'] += 1
      for w in why_invalid[:1]: log(f'  seed {seed}: an edit was thrown out: {w[:700]!r}')
      if result is None: status = 'fine'
      elif isinstance(result, str): counts['invalid-program'] += 1; status = result[:900]
      else:
        counts[result.kind] += 1
        status = f'{result.kind} at step {result.step}: {result.why[:400]} {sorted(set(result.tags))}'
      log(f'seed {seed} ({time.monotonic() - begin:.0f} s) {status}')
      if isinstance(result, str) and result.startswith('infra'): counts['infra'] += 1; counts['invalid-program'] -= 1
      results.write(json.dumps({'seed': seed, 'edits_arg': options.edits, 'avoid': options.avoid, 'engine': options.engine, 'fuzz': options.fuzz, 'at': time.strftime('%F %T'), 'saves': mine['edits'], 'events': dict(mine), 'status': status[:500]}) + '\n')
      results.flush()
      if isinstance(result, Failure):
        name = os.path.join(found, f'seed{seed}-{result.kind}')
        case.notes = f'seed {seed}: {result.kind} at step {result.step}: {result.why}'
        open(name + '.full.case', 'w').write(case.dump())
        if not options.no_shrink:
          small = shrink(options, case, result, options.shrink_time, log)
          open(name + '.case', 'w').write(small.dump())
          log(f'  -> {name}.case')
  finally:
    log(f'counts: {dict(counts)}')
    for text, n in refusals.most_common(30): log(f'  {n:4} {text}')
    if options.latency:
      l = sorted(options.latency); log(f'swaps: median {l[len(l) // 2]:.0f} ms, p90 {l[int(len(l) * .9)]:.0f} ms, max {l[-1]:.0f} ms')
  return 0


if __name__ == '__main__': sys.exit(main())
