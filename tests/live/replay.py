#!/usr/bin/env python3
"""Acceptance test for redactor-live: replays commits of real C++ projects as live edits.

For each commit: builds its parent with clang, starts the project's test program under
redactor-live, holds it at main() (replay_hold.c), writes the commit's files as saves, then lets
the tests run on the patched code and compares them, test by test, with a clean clang build of
the commit itself.

  replay.py run     --work DIR --engine BUILD/live REPO... [--count N | --range A..B | --commits C...]
  replay.py control --work DIR --engine BUILD/live REPO...    is it really the patched code that is tested?
  replay.py summary --work DIR [--results FILE...]

REPO is one of the names in REPOS below; DIR/REPO/src has to be its clone. Results are JSON lines
in DIR/results. For held-out repos only totals and reason categories are ever printed.
Runs untrusted code (the projects' builds and tests) with a throwaway HOME, but not in a sandbox.
"""
import argparse, collections, hashlib, json, os, re, shutil, signal, statistics, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.realpath(__file__))
SOURCES = ('.cpp', '.cc', '.cxx', '.inl')
HEADERS = ('.h', '.hpp', '.hh', '.hxx', '.ipp', '.tpp')

# control: a function whose body is replaced live (file, regex up to and with its `{`, what to put
# after it), at the newest commit; it has to make tests fail.
REPOS = {
  'tinyxml2': dict(set='dev', target='xmltest', program='xmltest', cwd='src', cmake=['-Dtinyxml2_BUILD_TESTING=ON', '-DBUILD_TESTING=ON'],
                   control=('tinyxml2.cpp', r'const char\* XMLElement::Attribute\([^{;]*\{', ' if (name) return nullptr; ')),
  'jsoncpp': dict(set='dev', target='jsoncpp_test', program=None, cwd='tmp',
                  cmake=['-DJSONCPP_WITH_POST_BUILD_UNITTEST=OFF', '-DBUILD_OBJECT_LIBS=OFF', '-DJSONCPP_WITH_TESTS=ON'],
                  control=('src/lib_json/json_value.cpp', r'ArrayIndex Value::size\(\) const \{', ' if (this) return 77; ')),
  'leveldb': dict(set='dev', target='leveldb_tests', program=None, cwd='tmp', submodules=['third_party/googletest'],
                  cmake=['-DLEVELDB_BUILD_BENCHMARKS=OFF', '-DLEVELDB_BUILD_TESTS=ON'],
                  control=('util/hash.cc', r'uint32_t Hash\([^{;]*\{', ' if (n) return 1; ')),
  'pugixml': dict(set='held-out', target='pugixml-check', program=None, cwd='src', cmake=['-DPUGIXML_BUILD_TESTS=ON', '-DBUILD_TESTING=ON'],
                  control=('src/pugixml.cpp', r'xml_attribute xml_node::attribute\(const char_t\* name_\) const\s*\{', ' if (name_) return xml_attribute(); ')),
  'yaml-cpp': dict(set='held-out', target='yaml-cpp-tests', program=None, cwd='tmp',
                   cmake=['-DYAML_CPP_BUILD_TESTS=ON', '-DYAML_CPP_BUILD_TOOLS=OFF', '-DBUILD_TESTING=ON'],
                   control=('src/scanner.cpp', r'bool Scanner::empty\(\)\s*\{', ' if (this) return true; ')),
  'ninja': dict(set='held-out', target='ninja_test', program=None, cwd='tmp', cmake=['-DBUILD_TESTING=ON'],
                control=('src/util.cc', r'void CanonicalizePath\(string\* path, uint64_t\* slash_bits\)\s*\{', ' if (path) return; ')),
}


ORDER = ['different', 'engine-error', 'refused', 'live', 'nothing-to-swap'] # the worst first


class Infrastructure(Exception):
  """The measurement failed, not what it measures."""


def oom_kills():
  """How many processes the kernel has killed for memory in the cgroups this runs in."""
  with open('/proc/self/cgroup') as f: path = f.read().strip().split('::', 1)[1]
  count = 0
  while path not in ('/', ''):
    try:
      with open(f'/sys/fs/cgroup{path}/memory.events') as f: count += sum(int(line.split()[1]) for line in f if line.startswith('oom_kill '))
    except OSError: pass
    path = os.path.dirname(path)
    if path.endswith('.service'): break # beyond it is the rest of the desktop
  return count


def sh(args, cwd=None, env=None, timeout=1800):
  """Runs a command in a process group of its own; (exit code, output, seconds)."""
  start = time.monotonic()
  p = subprocess.Popen(args, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
  try:
    out, _ = p.communicate(timeout=timeout)
    code = p.returncode
  except subprocess.TimeoutExpired:
    os.killpg(p.pid, signal.SIGKILL)
    out, _ = p.communicate()
    code = 'timeout'
  return code, out.decode('utf-8', 'replace'), time.monotonic() - start


def session_cpu(sid):
  """{pid: cpu ticks} of the processes in a session that was started here."""
  found = {}
  for pid in filter(str.isdigit, os.listdir('/proc')):
    try:
      with open(f'/proc/{pid}/stat') as f: fields = f.read().rsplit(')', 1)[1].split()
    except OSError: continue
    if int(fields[3]) == sid and fields[0] != 'Z': found[int(pid)] = int(fields[11]) + int(fields[12])
  return found


def cpu_busy(seconds=0.3):
  def read():
    with open('/proc/stat') as f: v = [int(x) for x in f.readline().split()[1:9]]
    return sum(v), v[3] + v[4]
  a = read(); time.sleep(seconds); b = read()
  return 1 - (b[1] - a[1]) / max(1, b[0] - a[0])


def parse_tests(output, code):
  """{test: status} out of what the frameworks of these projects print, and how the program ended."""
  tests = {}
  seen = collections.Counter()
  for line in output.splitlines():
    line = line.rstrip()
    if m := re.match(r'\[\s*(OK|FAILED|SKIPPED)\s*\] ([^\s,]+)(?:, .*?)?(?: \(\d+ ms\))?$', line): tests[m[2]] = m[1]     # googletest
    elif m := re.match(r'\[(pass|fail)\]\s?(.*)', line):                                                                  # tinyxml2
      seen[m[2][:160]] += 1
      tests[f'{m[2][:160]} #{seen[m[2][:160]]}'] = m[1]
    elif m := re.match(r'Testing (\S+): (.*)', line):                                                                     # jsoncpp
      last = m[1]
      tests[last] = m[2] if m[2] in ('OK', 'FAILED') else 'unfinished'
    elif line in ('OK', 'FAILED') and tests and list(tests.values())[-1] == 'unfinished': tests[list(tests)[-1]] = line
    elif m := re.match(r'Test (.+?) failed(?:: | for )(.*)', line): tests[m[1]] = 'failed'                                # pugixml
    elif m := re.match(r'(?:Success|FAILURE): (.*)', line): tests['(total)'] = m[1]
  tests['(exit)'] = str(code)
  return tests


def compare(live, clean):
  return {name: [clean.get(name, 'absent'), live.get(name, 'absent')] for name in sorted(set(live) | set(clean)) if live.get(name) != clean.get(name)}


def reason_of(event):
  """A refusal's category: no names, lines or code in it."""
  detail, kind = event.get('detail', ''), event['event']
  if kind == 'bad-code': return 'bad-code: rejects code that clang builds' + (' (braces or #ifs)' if "don't match" in detail else '')
  if 'is a header, or not' in detail: return 'a header' if event['file'].endswith(HEADERS) else 'a source file new to the program'
  for text in ('a declaration outside function bodies changed', 'a preprocessor line changed', 'a declaration was removed', 'defined more than once'):
    if text in detail: return text
  if 'was saved after the program was built' in detail: return 'a source is newer than the program'
  if 'needs a build first' in detail: return 'an earlier save is waiting for a build'
  if 'the signature of' in detail: return "a function's signature changed"
  if "live compiler can't parse" in detail: return "the live compiler can't parse the file"
  if detail.startswith('main changed') or re.search(r'`(?:int )?main\b', detail): return 'main() changed'
  for text, reason in (('the layout of', "a class's layout changed"), ('the virtual functions or bases of', "a class's virtual functions or bases changed"),
                       ('thread_local', 'a thread_local variable'), ('initial value of', "a variable's initial value changed"), ('is initialized another way', "a variable's initial value changed"),
                       ('static variable', 'a static variable changed'), ('live compiler crashed', 'the live compiler crashed on the edit'),
                       ("live compiler can't", "the live compiler can't compile the file"), ('says how to build', 'a build file'), ('is C, which', 'a C file'),
                       ('needs a debug build', 'not a debug build'), ('constructor', 'a constructor that would have to run or be undone'),
                       ('was removed, but another file uses it', 'something other files use was removed or changed'), ('which other files use', 'something other files use was removed or changed'),
                       ('lambda', 'a lambda that can\'t be matched'), ('nothing in the program defines', 'needs something the program does not have'),
                       ("isn't part of the running program", 'a source file new to the program')):
    if text in detail: return reason
  detail = re.sub(r'[\w+./-]+\.(?:cpp|cc|cxx|c|hpp|hh|hxx|h|inl|ipp|tpp|inc|def|txt|cmake)\b', '_', detail)
  line = re.sub(r'`[^`]*`|\'[^\']*\'|"[^"]*"|\b_Z\w+|/\S+|\b0x[0-9a-f]+|\d+', '_', detail.split('\n')[0])
  return 'other: ' + line[:110]


class Live:
  """redactor-live with a held test program under it."""

  def __init__(self, repo, warm):
    self.repo, self.events, self.ready = repo, [], threading.Condition()
    self.dir = os.path.join(repo.work, 'hold')
    shutil.rmtree(self.dir, ignore_errors=True)
    os.makedirs(self.dir)
    self.output = os.path.join(self.dir, 'output')
    repo.fresh_tmp()
    repo.as_built()
    env = dict(repo.env, LD_PRELOAD=repo.hold, REPLAY_HOLD_PROGRAM=os.path.realpath(repo.program), REPLAY_HOLD_DIR=self.dir, REPLAY_HOLD_OUTPUT=self.output)
    args = [os.path.join(repo.engine, 'redactor-live'), '-p', repo.build, '-s', repo.src, '--no-build', '--json', '--cwd', repo.cwd]
    for path in warm: args += ['--warm', path]
    self.errors = open(os.path.join(self.dir, 'engine-stderr'), 'wb')
    self.p = subprocess.Popen(args + [repo.program], cwd=repo.work, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=self.errors, start_new_session=True)
    threading.Thread(target=self.read, daemon=True).start()

  def read(self):
    for line in self.p.stdout:
      now = time.monotonic()
      try: event = json.loads(line.decode('utf-8', 'replace'))
      except ValueError: continue
      with self.ready: self.events.append((now, event)); self.ready.notify_all()
    with self.ready: self.events.append((time.monotonic(), {'event': 'engine-ended'})); self.ready.notify_all()

  def wait(self, since, want, timeout):
    """The first event from index `since` on that `want` accepts, or that ends it all."""
    def find():
      for t, e in self.events[since:]:
        if want(e) or e['event'] in ('engine-ended', 'exited', 'error'): return t, e
    with self.ready:
      self.ready.wait_for(find, timeout)
      return find() or (time.monotonic(), {'event': 'timeout'})

  def held(self):
    t, e = self.wait(0, lambda e: e['event'] == 'running', 120)
    if e['event'] != 'running': return e
    deadline = time.monotonic() + 30
    while not os.path.exists(os.path.join(self.dir, 'held')):
      if time.monotonic() > deadline: return {'event': 'error', 'detail': 'the program never got to main()'}
      time.sleep(0.01)
    return None

  def settle(self, limit=90):
    """Until the engine is idle (it has parsed what it was told to warm)."""
    end, before, quiet = time.monotonic() + limit, None, 0
    held = {int(e['detail'].split()[1]) for _, e in self.events if e['event'] == 'running'}
    while time.monotonic() < end and quiet < 4:
      now = {pid: cpu for pid, cpu in session_cpu(self.p.pid).items() if pid not in held}
      quiet = quiet + 1 if now == before else 0
      before = now
      time.sleep(0.25)

  def save(self, path, data):
    for _ in range(20): # the harness's own builds shouldn't be in the numbers
      busy = cpu_busy()
      if busy < 0.35: break
    since, load, start = len(self.events), os.getloadavg()[0], time.monotonic()
    with open(path, 'wb') as f: f.write(data)
    at, event = self.wait(since, lambda e: e.get('file') and os.path.realpath(e['file']) == os.path.realpath(path), 180)
    return dict(event, file=os.path.relpath(path, self.repo.src), latency=(at - start) * 1000, load=load, busy=round(busy, 2))

  def run_tests(self):
    size = os.path.getsize(self.output)
    if size: raise RuntimeError('the program printed something before it was let go: ' + str(size))
    since = len(self.events)
    open(os.path.join(self.dir, 'go'), 'w').close()
    _, e = self.wait(since, lambda e: False, self.repo.timeout)
    code = int(e['detail'].split()[1]) if e['event'] == 'exited' else e['event']
    with open(self.output, 'rb') as f: return parse_tests(f.read().decode('utf-8', 'replace'), code)

  def stop(self):
    if self.p.poll() is None:
      self.p.send_signal(signal.SIGTERM)
      try: self.p.wait(10)
      except subprocess.TimeoutExpired: pass
    for pid in session_cpu(self.p.pid): # only what it started
      try: os.kill(pid, signal.SIGKILL)
      except OSError: pass
    self.p.wait()
    self.errors.close()


class Repo:
  def __init__(self, name, options):
    self.name, self.config = name, REPOS[name]
    self.work = os.path.realpath(os.path.join(options.work, name))
    self.src, self.build = os.path.join(self.work, 'src'), os.path.join(self.work, 'b')
    self.tmp = os.path.join(self.work, 'tmp')
    self.home = os.path.join(options.work, 'home')
    self.cwd = {'src': self.src, 'tmp': self.tmp}[self.config['cwd']]
    self.timeout, self.jobs = options.timeout, options.jobs
    self.engine, self.hold = options.snapshot, options.hold
    self.env = {'PATH': '/usr/bin:/bin', 'HOME': self.home, 'LANG': 'C.UTF-8', 'TMPDIR': self.tmp, 'TEST_TMPDIR': self.tmp,
                'CCACHE_DIR': os.path.join(options.work, 'ccache'), 'GIT_CONFIG_NOSYSTEM': '1', 'GIT_TERMINAL_PROMPT': '0'}
    # The compiler may be one that is only unpacked somewhere: found on our own PATH, with its libraries.
    self.cc, self.cxx = (shutil.which(os.environ.get(var, name)) for var, name in (('LIVE_CC', 'clang-23'), ('LIVE_CXX', 'clang++-23')))
    if not self.cc or not self.cxx: sys.exit('replay.py: clang-23 and clang++-23 are not on the PATH (or set LIVE_CC and LIVE_CXX)')
    if 'LD_LIBRARY_PATH' in os.environ: self.env['LD_LIBRARY_PATH'] = os.environ['LD_LIBRARY_PATH']
    # The binary itself: pip's `cmake` is a script that needs the real HOME.
    root = subprocess.run(['cmake', '-P', '/dev/stdin'], input='message(${CMAKE_COMMAND})', capture_output=True, text=True).stderr.strip()
    self.cmake = root or shutil.which('cmake')
    self.program = None

  def git(self, *args, raw=False):
    out = subprocess.run(['git', '-C', self.src, *args], env=self.env, stdin=subprocess.DEVNULL, capture_output=True, check=True).stdout
    return out if raw else out.decode('utf-8', 'replace')

  def fresh_tmp(self):
    shutil.rmtree(self.tmp, ignore_errors=True)
    os.makedirs(self.tmp)

  def checkout(self, commit):
    self.git('checkout', '-q', '-f', '--detach', commit)
    subs = self.config.get('submodules', [])
    if subs: self.git('submodule', 'update', '-q', '--init', '--force', *subs)
    self.git('clean', '-fdqx')

  def configure_and_build(self):
    """A clean clang build of what is checked out; an error or None."""
    shutil.rmtree(self.build, ignore_errors=True)
    self.fresh_tmp()
    # ccache only saves time: the same compiler on the same input, and the engine never sees it.
    args = [self.cmake, '-S', self.src, '-B', self.build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Debug', '-DCMAKE_CXX_COMPILER=' + self.cxx, '-DCMAKE_C_COMPILER=' + self.cc,
            '-DCMAKE_CXX_FLAGS=-fpatchable-function-entry=5', '-DCMAKE_CXX_SCAN_FOR_MODULES=OFF', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
            '-DBUILD_SHARED_LIBS=OFF', '-DCMAKE_CXX_COMPILER_LAUNCHER=ccache', '-DCMAKE_C_COMPILER_LAUNCHER=ccache', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
            '-DFETCHCONTENT_BASE_DIR=' + os.path.join(self.work, 'deps'), *self.config['cmake']]
    code, out, _ = sh(args, env=self.env)
    if code != 0: return 'configure: ' + out[-1500:]
    code, out, _ = sh([self.cmake, '--build', self.build, '--target', self.config['target'], '-j', str(self.jobs)], env=self.env)
    if code != 0: return 'build: ' + out[-1500:]
    commands = os.path.join(self.build, 'compile_commands.json')
    with open(commands) as f: entries = json.load(f)
    for e in entries: e['command'] = re.sub(r'^\S*ccache\s+', '', e['command'])
    with open(commands, 'w') as f: json.dump(entries, f, indent=1)
    found = [os.path.join(d, self.config['target']) for d, _, files in os.walk(self.build) if self.config['target'] in files]
    found = [f for f in found if os.access(f, os.X_OK)]
    if not found: return 'build: no program'
    self.program = found[0]
    self.built = {}
    for path in self.parts():
      full = os.path.join(self.src, path)
      with open(full, 'rb') as f: self.built[path] = hashlib.sha256(f.read()).digest(), os.stat(full).st_mtime_ns
    return None

  def as_built(self):
    """Gives files put back by a checkout the time they had when the program was built from them, if they
    have the same text. Otherwise the engine rightly takes them for files saved since the build."""
    for path, (digest, time_ns) in self.built.items():
      full = os.path.join(self.src, path)
      if not os.path.isfile(full): continue
      with open(full, 'rb') as f: same = hashlib.sha256(f.read()).digest() == digest
      if same: os.utime(full, ns=(time_ns, time_ns))

  def parts(self):
    """The files under src that went into the test program."""
    def ninja(*args): return subprocess.run(['ninja', '-C', self.build, *args], env=self.env, capture_output=True, text=True).stdout
    inputs = set(ninja('-t', 'inputs', self.config['target']).split('\n'))
    files, wanted = set(), False
    for line in ninja('-t', 'deps').split('\n'):
      if line and not line[0].isspace(): wanted = line.split(':')[0] in inputs
      elif wanted and line.strip(): files.add(os.path.realpath(os.path.join(self.build, line.strip())))
    return {os.path.relpath(f, self.src) for f in files if f.startswith(self.src + '/')}

  def clean_tests(self):
    self.fresh_tmp()
    code, out, seconds = sh([self.program], cwd=self.cwd, env=self.env, timeout=self.timeout)
    if isinstance(code, int) and code < 0: code = 128 - code # as redactor-live says it
    return parse_tests(out, code), seconds

  def commits(self, options):
    if options.commits: return [self.git('rev-parse', c).strip() for c in options.commits]
    kinds = ['*' + e for e in SOURCES + HEADERS]
    head = options.range or 'origin/HEAD'
    return self.git('log', '--no-merges', '--min-parents=1', '--format=%H', head, '--', *kinds).split()


def replay(repo, commit, options):
  """One commit; the record of it."""
  record = {'repo': repo.name, 'set': repo.config['set'], 'commit': commit, 'engine': options.engine_id, 'time': time.strftime('%F %T')}
  parent = repo.git('rev-parse', commit + '^').strip()
  changes = [line.split('\t', 1) for line in repo.git('diff', '--no-renames', '--name-status', parent, commit).splitlines()]
  code = [p for s, p in changes if p.endswith(SOURCES + HEADERS)]

  def unusable(why, detail=''): return dict(record, result='unusable', reason=why, detail=detail)

  # What doesn't depend on the engine is measured once per commit.
  cache = os.path.join(options.work, 'cache', f'{repo.name}-{commit}.json')
  known = {}
  if os.path.exists(cache):
    with open(cache) as f: known = json.load(f)
  kills = oom_kills()
  def check_memory():
    if oom_kills() != kills: raise Infrastructure('the kernel killed a process for memory')
  def keep(**values):
    check_memory()
    known.update(values)
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    with open(cache + '.new', 'w') as f: json.dump(known, f)
    os.rename(cache + '.new', cache)

  if 'child' not in known:
    child = {}
    repo.checkout(commit)
    if error := repo.configure_and_build(): child['unusable'] = ['the commit does not build', error]
    else:
      child['parts'] = sorted(repo.parts())
      child['clean'], child['seconds'] = repo.clean_tests()
      repo.git('checkout', '-q', '-f', commit) # what the tests wrote
      again, _ = repo.clean_tests()
      if child['clean'] != again: child['unusable'] = ['its tests are flaky', json.dumps(compare(again, child['clean']))[:1500]]
      elif len(again) < 2: child['unusable'] = ['no test results to compare', '']
    keep(child=child)
  if known['child'].get('unusable'): return unusable(*known['child']['unusable'])
  clean = known['child']['clean']
  record['clean_tests'], record['test_seconds'] = len(clean) - 1, round(known['child']['seconds'], 1)

  if known.get('nothing'): return unusable('changes nothing in the test program')
  repo.checkout(parent)
  if error := known.get('parent_error') or repo.configure_and_build():
    keep(parent_error=error)
    return unusable('the parent does not build', error)
  parts = set(known['child']['parts']) | repo.parts()
  live_files = [p for p in code if p in parts]
  if not live_files:
    keep(nothing=True)
    return unusable('changes nothing in the test program')
  record['other_files'] = [p for s, p in changes if p not in live_files]
  # As someone who wants it to compile would save them: declarations, definitions, tests.
  saved = [p for s, p in changes if p in live_files and s != 'D']
  saved.sort(key=lambda p: (not p.endswith(HEADERS), 'test' in p.lower(), p))
  record['deleted'] = [p for s, p in changes if p in live_files and s == 'D']
  contents = {p: repo.git('show', f'{commit}:{p}', raw=True) for p in saved}

  def parent_tree():
    repo.checkout(parent)
    for status, path in changes: # data, build files and the like: there before the program starts
      if path in saved: continue
      full = os.path.join(repo.src, path)
      if status == 'D':
        if os.path.exists(full): os.unlink(full)
      elif not os.path.isdir(full):
        os.makedirs(os.path.dirname(full), exist_ok=True)
        if repo.git('ls-tree', commit, '--', path).startswith('160000'): continue
        with open(full, 'wb') as f: f.write(repo.git('show', f'{commit}:{path}', raw=True))

  # Would the tests notice if nothing had been patched?
  if 'tells_parent' not in known:
    parent_tree()
    keep(tells_parent=bool(compare(repo.clean_tests()[0], clean)))
  record['tests_tell_parent'] = known['tells_parent']

  runs = []
  for warm in (False, True):
    parent_tree()
    run = {'warm': warm, 'events': []}
    runs.append(run)
    live = Live(repo, [os.path.join(repo.src, p) for p in saved if p.endswith(SOURCES)][:2] if warm else [])
    try:
      if problem := live.held():
        run['result'], run['reason'] = 'engine-error', f"start: {problem['event']}: {problem.get('detail', '')[:400]}"
        continue
      if warm: live.settle()
      for path in saved:
        os.makedirs(os.path.dirname(os.path.join(repo.src, path)), exist_ok=True)
        run['events'].append(event := live.save(os.path.join(repo.src, path), contents[path]))
        if event['event'] in ('timeout', 'engine-ended', 'exited', 'error'): break
      kinds = [e['event'] for e in run['events']]
      refused = [e for e in run['events'] if e['event'] in ('needs-build', 'bad-code')]
      if any(k in ('timeout', 'engine-ended', 'exited', 'error') for k in kinds): run['result'], run['reason'] = 'engine-error', 'during a save: ' + kinds[-1]
      elif refused: run['result'], run['reason'] = 'refused', reason_of(refused[0])
      else:
        run['different'] = compare(live.run_tests(), clean)
        run['result'] = 'different' if run['different'] else 'live' if 'swapped' in kinds else 'nothing-to-swap'
    finally:
      live.stop()
      with open(os.path.join(live.dir, 'engine-stderr'), 'rb') as f: run['stderr'] = f.read()[-600:].decode('utf-8', 'replace')
  check_memory()
  record['runs'] = runs
  # Held at its very start, main() can still be replaced here; in a program that is already in it, it can't.
  record['edits_main'] = any(e['event'] == 'swapped' and 'main' in re.split(r'[,\s]+', e.get('detail', '')) for run in runs for e in run['events'])
  # The worse of the two.
  worst = min(runs, key=lambda r: ORDER.index(r['result']))
  record['result'], record['reason'] = worst['result'], worst.get('reason', '')
  if len({r['result'] for r in runs}) > 1: record['runs_disagree'] = True
  if record['result'] == 'refused' and not options.no_fallback:
    # What the refusal costs: the build from the parent's to the commit's, without ccache.
    parent_tree()
    for path in saved:
      with open(os.path.join(repo.src, path), 'wb') as f: f.write(contents[path])
    code, _, seconds = sh([repo.cmake, '--build', repo.build, '--target', repo.config['target'], '-j', str(repo.jobs)], env=dict(repo.env, CCACHE_DISABLE='1'))
    if code == 0: record['fallback_ms'] = round(seconds * 1000)
  return record


def control(repo, options):
  """Three programs held at main(): untouched, with a function broken live, and broken then mended."""
  commit = repo.git('rev-parse', 'origin/HEAD').strip()
  kills = oom_kills()
  repo.checkout(commit)
  if error := repo.configure_and_build(): return print(repo.name, 'does not build:', error)
  clean, _ = repo.clean_tests()
  file, pattern, code = repo.config['control']
  path = os.path.join(repo.src, file)
  with open(path, 'rb') as f: good = f.read()
  m = re.search(pattern.encode(), good)
  if not m: return print(repo.name, 'control: its function is not in', file)
  bad = good[:m.end()] + code.encode() + good[m.end():]
  record = {'control': repo.name, 'set': repo.config['set'], 'commit': commit, 'engine': options.engine_id, 'tests': len(clean) - 1}
  for name, saves in (('untouched', []), ('broken', [bad]), ('mended', [bad, good])):
    repo.checkout(commit)
    live = Live(repo, [])
    try:
      if problem := live.held():
        record[name] = {'problem': problem}
        continue
      events = [live.save(path, data) for data in saves]
      wrong = compare(live.run_tests(), clean) if all(e['event'] == 'swapped' for e in events) else None
      record[name] = {'events': [e['event'] for e in events], 'tests_changed': None if wrong is None else len(wrong)}
      if wrong and repo.config['set'] == 'dev': record[name]['examples'] = dict(list(wrong.items())[:4])
      if wrong is None: record[name]['reasons'] = [reason_of(e) for e in events if e['event'] in ('needs-build', 'bad-code')]
      if wrong is None and repo.config['set'] == 'dev': record[name]['details'] = [e.get('detail', '')[:1500] for e in events]
    finally: live.stop()
  if oom_kills() != kills: raise Infrastructure('the kernel killed a process for memory')
  counts = {k: record[k].get('tests_changed') for k in ('untouched', 'broken', 'mended')}
  record['proven'] = counts['untouched'] == 0 and bool(counts['broken']) and counts['mended'] == 0
  with open(os.path.join(options.work, 'results', 'control.jsonl'), 'a') as f: f.write(json.dumps(record) + '\n')
  print(f"{repo.name}: {'PROVEN' if record['proven'] else 'NOT PROVEN'} {json.dumps({k: record[k] for k in ('untouched', 'broken', 'mended')})}", flush=True)


def p90(values): return sorted(values)[max(0, -(-len(values) * 9 // 10) - 1)]


def summary(records, out=print):
  for which in ('dev', 'held-out'):
    rows = [r for r in records if r['set'] == which]
    if not rows: continue
    count = collections.Counter(r['result'] for r in rows)
    usable = [r for r in rows if r['result'] != 'unusable']
    out(f"\n== {which}: {', '.join(sorted({r['repo'] for r in rows}))}; engine {', '.join(sorted({r['engine'] for r in rows}))}")
    out(f"commits looked at {len(rows)}, usable {len(usable)}, unusable {count['unusable']}")
    for why, n in collections.Counter(r['reason'] for r in rows if r['result'] == 'unusable').most_common(): out(f'    {n:3} {why}')
    if not usable: continue
    share = lambda n: f'{n:3} ({100 * n / len(usable):.0f}%)'
    out(f"  live, tests match    {share(count['live'])}, of which the tests tell from the unpatched parent: {sum(r['result'] == 'live' and r['tests_tell_parent'] for r in rows)}")
    if n := sum(r['result'] == 'live' and bool(r.get('edits_main')) for r in rows): out(f'      {n:3} of them only because main() had not started: it was edited, and a program already running would not have it')
    out(f"  live, DIFFERENT      {share(count['different'])}")
    out(f"  only comments, match {share(count['nothing-to-swap'])}")
    out(f"  refused              {share(count['refused'])}")
    out(f"  engine error         {share(count['engine-error'])}")
    if n := sum(bool(r.get('runs_disagree')) for r in rows): out(f'  (the cold and the warm run disagree on {n}; the worse one counts)')
    saves = [e for r in usable for run in r['runs'] for e in run['events']]
    swaps = [e for e in saves if e['event'] == 'swapped']
    out(f"  saves: {dict(collections.Counter(e['event'] for e in saves).most_common())} (each commit is replayed twice)")
    for name, some in (('warm', [e for e in swaps if e['waitMs'] < 5]), ('first parse', [e for e in swaps if e['waitMs'] >= 5])):
      if not some: continue
      ms = [e['latency'] for e in some]
      out(f"  swapped, {name}: n {len(ms)}, median {statistics.median(ms):.0f} ms, p90 {p90(ms):.0f} ms, max {max(ms):.0f} ms, load average median {statistics.median(e['load'] for e in some):.1f}, max {max(e['load'] for e in some):.1f}")
      calm = [e['latency'] for e in some if e['load'] <= 4]
      if len(calm) < len(ms): out(f"      of these at a load average up to 4: n {len(calm)}" + (f", median {statistics.median(calm):.0f} ms, p90 {p90(calm):.0f} ms" if calm else ''))
    # What each commit's author would have waited: the warm run's saves, or the build it fell back to.
    waits = [sum(e['latency'] for e in r['runs'][1]['events']) if r['result'] in ('live', 'nothing-to-swap') else r.get('fallback_ms') for r in usable]
    known = [w for w in waits if w is not None]
    if known: out(f"  per commit, save to running code, builds for refused ones included: median {statistics.median(known):.0f} ms, p90 {p90(known):.0f} ms (n {len(known)})")
    ranked = collections.Counter(r['reason'] for r in rows if r['result'] == 'refused')
    if ranked: out('  why refused (the first reason of each commit):')
    for why, n in ranked.most_common(): out(f'    {n:3} {why}')
    ranked = collections.Counter(why for r in usable for why in {reason_of(e) for run in r['runs'] for e in run['events'] if e['event'] in ('needs-build', 'bad-code')})
    if ranked: out('  every reason met (commits with it):')
    for why, n in ranked.most_common(): out(f'    {n:3} {why}')
    for r in rows:
      if r['result'] == 'engine-error': out(f"    engine error: {r['reason'] if which == 'dev' else r['reason'][:60]}")


def load_results(options):
  records = {}
  directory = os.path.join(options.work, 'results')
  for name in options.results or sorted(os.path.join(directory, f) for f in os.listdir(directory) if f.startswith('replay-')):
    with open(name) as f:
      for line in f:
        r = json.loads(line)
        old = records.get((r['repo'], r['commit'], r['engine']))
        if old and old['result'] != 'unusable' != r['result']:
          # Measured again because the machine was busy: the latencies of the quieter time, the worse result of the two.
          load = lambda x: max((e['load'] for run in x['runs'] for e in run['events']), default=0)
          quiet, worse = min(old, r, key=load), min(old, r, key=lambda x: ORDER.index(x['result']))
          r = dict(quiet, **{k: worse.get(k) for k in ('result', 'reason', 'runs_disagree')})
          if old['result'] != worse['result'] or quiet['result'] != worse['result']: r['runs_disagree'] = True
        records[r['repo'], r['commit'], r['engine']] = r
  return list(records.values())


def main():
  p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
  p.add_argument('command', choices=['run', 'control', 'summary'])
  p.add_argument('repos', nargs='*')
  p.add_argument('--work', required=True)
  p.add_argument('--engine')
  p.add_argument('--count', type=int, default=10, help='usable commits wanted per repo, newest first')
  p.add_argument('--range')
  p.add_argument('--commits', nargs='*')
  p.add_argument('--results', nargs='*')
  p.add_argument('--number', type=int, help=argparse.SUPPRESS) # of a wrapped commit
  p.add_argument('--wrap', help='run each commit (or control) as a job of its own under this command, a memory cap say')
  p.add_argument('--jobs', type=int, default=1)
  p.add_argument('--timeout', type=float, default=400, help='seconds for a test run')
  p.add_argument('--no-fallback', action='store_true')
  p.add_argument('--redo-load', type=float, help='with --wrap: also commits with a swap at a load average above this')
  p.add_argument('--redo', action='store_true', help='also commits this engine has replayed already')
  options = p.parse_args()
  options.work = os.path.realpath(options.work)
  if options.command == 'summary':
    records = load_results(options)
    for engine in sorted({r['engine'] for r in records}, key=lambda e: min(r['time'] for r in records if r['engine'] == e)):
      if options.engine in (None, engine): summary([r for r in records if r['engine'] == engine]) # never two versions in one table
    return

  # The engine is being worked on: a batch uses one copy of it.
  digest = hashlib.sha256()
  for name in ('redactor-live', 'libredactor_live_agent.so'):
    with open(os.path.join(options.engine, name), 'rb') as f: digest.update(f.read())
  options.engine_id = digest.hexdigest()[:10]
  options.snapshot = os.path.join(options.work, 'engine-' + options.engine_id)
  if not os.path.isdir(options.snapshot):
    os.makedirs(options.snapshot + '.new')
    for name in ('redactor-live', 'libredactor_live_agent.so'): shutil.copy2(os.path.join(options.engine, name), options.snapshot + '.new')
    os.rename(options.snapshot + '.new', options.snapshot)
  options.hold = os.path.join(options.snapshot, 'replay_hold.so')
  subprocess.run(['cc', '-shared', '-fPIC', '-O1', '-o', options.hold, os.path.join(HERE, 'replay_hold.c'), '-ldl'], check=True)
  os.makedirs(os.path.join(options.work, 'home'), exist_ok=True)
  os.makedirs(os.path.join(options.work, 'results'), exist_ok=True)

  results = os.path.join(options.work, 'results', f'replay-{options.engine_id}.jsonl')
  def done():
    if not os.path.exists(results): return {}
    with open(results) as f: return {(r['repo'], r['commit']): r for r in map(json.loads, f)}
  def wrapped(name, *more):
    """The same in a job of its own; whether it got to its end."""
    args = [options.wrap, sys.executable, '-I', os.path.realpath(__file__), options.command, name, '--work', options.work, '--engine', options.snapshot,
            '--jobs', str(options.jobs), '--timeout', str(options.timeout), *more]
    attempt = 0
    while attempt < 2:
      code = subprocess.run(args, stdin=subprocess.DEVNULL).returncode
      if code == 0: return True
      if code == 75: # nothing ran: no memory to be had yet
        print(f"{time.strftime('%T')} {name} waits for memory", flush=True)
        time.sleep(30)
        continue
      attempt += 1
      with open(os.path.join(options.work, 'results', 'infrastructure.jsonl'), 'a') as f:
        f.write(json.dumps({'repo': name, 'args': more, 'code': code, 'engine': options.engine_id, 'time': time.strftime('%F %T')}) + '\n')
      print(f"{time.strftime('%T')} {name} infrastructure failure, exit {code}, attempt {attempt}", flush=True)
    return False

  def busy(record):
    """Whether its latencies are to be measured again: chosen by the load, whatever they are."""
    return options.redo_load and any(e['load'] > options.redo_load for run in record.get('runs', []) for e in run['events'] if e['event'] == 'swapped')

  for name in options.repos:
    repo = Repo(name, options)
    if options.command == 'control':
      wrapped(name) if options.wrap else control(repo, options)
      continue
    usable = 0
    for number, commit in enumerate(repo.commits(options)):
      if usable >= options.count and not options.commits: break
      record = done().get((name, commit))
      if options.wrap:
        if (not record or busy(record)) and wrapped(name, '--commits', commit, '--number', str(number + 1), *(['--redo'] if record else [])): record = done().get((name, commit))
      elif not record or options.redo:
        start = time.monotonic()
        record = replay(repo, commit, options)
        record['seconds'] = round(time.monotonic() - start)
        with open(results, 'a') as f: f.write(json.dumps(record) + '\n')
        label = commit[:9] if record['set'] == 'dev' else f'#{options.number or number + 1}'
        swaps = [round(e['latency']) for run in record.get('runs', []) for e in run['events'] if e['event'] == 'swapped']
        print(f"{time.strftime('%T')} {name} {label} {record['result']} {record['reason']} {swaps or ''} {record['seconds']}s", flush=True)
      usable += bool(record) and record['result'] != 'unusable'
  if options.command == 'run' and not options.number: summary(load_results(argparse.Namespace(work=options.work, results=[results])))


if __name__ == '__main__':
  try: main()
  except Infrastructure as e: sys.exit(f'infrastructure: {e}')
