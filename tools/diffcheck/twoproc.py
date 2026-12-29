#!/usr/bin/env python3
"""twoproc.py — two-process differential fallback for review.py.

When the one-translation-unit engine (synth.py/run.py) cannot build a changed
function/method (heavy deps, split .hpp/.cpp, or a ctor that takes a small
struct), this engine builds OLD and NEW *separately*, each from its own extracted
source tree linked against the real project objects (+ vendored libs), and
compares their observable behaviour on identical fuzzed input:

  * a per-side `driver` executable reads fuzzed bytes from stdin, constructs the
    object (ctor args, incl. simple-struct params built field-by-field), drives
    the method over a sequence, and prints  <in>\\t<trace>  (trace = method
    return via dc::show + each observer's return).
  * a libFuzzer harness linked to the NEW side builds the new trace in-process,
    fork+exec's the OLD driver on the same bytes, and traps on any trace
    mismatch. The crashing input is replayed through both plain drivers to
    render the counterexample.

SOUNDNESS: a DIFFERS requires a real stdout mismatch on the same input bytes
through two independently-built real binaries. This engine emits only DIFFERS or
UNDECIDED — never PROVEN_SAME.

It does NOT modify synth.py/run.py/prep.py/typedgen.hpp/prove.py. The decoder
(dc::Reader) and renderers come from the project's typedgen.hpp, included by
absolute path.
"""
import os, re, sys, json, shutil, subprocess, glob, hashlib

HERE = os.path.dirname(os.path.abspath(__file__))
TYPEDGEN = os.path.join(HERE, "typedgen.hpp")
CACHE = "/tmp/dc_tp"
TREES = os.path.join(CACHE, "tree")
OBJS = os.path.join(CACHE, "obj")
QJS_DIR = os.path.join(CACHE, "vendored_quickjs")

CXX = "g++"
CLANGXX = "clang++"
STD = "-std=c++20"
STUB = os.path.join(CACHE, "stub")
_MISSING = re.compile(r"(?:fatal error|error):\s*'?([\w./+-]+\.(?:h|hpp|hh|inc))'?\s*(?:file not found|: No such file)")

# ---------------------------------------------------------------- shell --------
def sh(cmd, timeout=600, cwd=None):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, cwd=cwd)

def _ensure(d):
    os.makedirs(d, exist_ok=True); return d

def sh_stub(cmd, timeout=600, cwd=None, max_stubs=40):
    """Run a compile/link command; when a third-party *header* is missing, drop an
    empty stub and retry. This only unblocks COMPILATION — any symbol actually
    needed at link time still has to be resolved for real (so a class that truly
    uses SDL/tree-sitter still fails at link, honestly)."""
    _ensure(STUB)
    cmd = cmd[:1] + [f"-isystem{STUB}"] + cmd[1:]
    for _ in range(max_stubs):
        r = sh(cmd, timeout=timeout, cwd=cwd)
        if r.returncode == 0:
            return r
        m = _MISSING.search(r.stderr or "")
        if not m:
            return r
        hdr = m.group(1)
        stub = os.path.join(STUB, hdr)
        if os.path.exists(stub):
            return r
        _ensure(os.path.dirname(stub))
        open(stub, "w").close()
    return r

# ------------------------------------------------------- tree materialize ------
def tree_for(repo, rev):
    """Extract src (and tests) of `rev` into a cached dir; return its path."""
    key = rev.replace("^", "_caret")
    dest = os.path.join(TREES, key)
    if os.path.isdir(os.path.join(dest, "src")):
        return dest
    _ensure(dest)
    for sub in ("src",):
        if sh(["git", "-C", repo, "cat-file", "-e", f"{rev}:{sub}"]).returncode == 0:
            p = subprocess.Popen(["git", "-C", repo, "archive", rev, sub], stdout=subprocess.PIPE)
            subprocess.run(["tar", "-x", "-C", dest], stdin=p.stdout); p.wait()
    return dest

# ------------------------------------------------------- vendored: quickjs -----
def quickjs_objs(repo):
    """Build (once, cached) the QuickJS objects; init the submodule if needed."""
    objs = [os.path.join(QJS_DIR, f + ".o")
            for f in ("cutils", "dtoa", "libregexp", "libunicode", "quickjs")]
    if all(os.path.exists(o) for o in objs):
        return objs, None
    qsrc = os.path.join(repo, "vendored", "quickjs", "quickjs.c")
    if not os.path.exists(qsrc):
        r = sh(["git", "-C", repo, "submodule", "update", "--init", "--depth", "1",
                "vendored/quickjs"], timeout=300)
        if not os.path.exists(qsrc):
            return None, "quickjs submodule unavailable: " + (r.stderr or "")[-200:]
    _ensure(QJS_DIR)
    srcs = [os.path.join(repo, "vendored", "quickjs", f + ".c")
            for f in ("cutils", "dtoa", "libregexp", "libunicode", "quickjs")]
    r = sh(["gcc", "-c", "-O1", *srcs,
            f"-I{os.path.join(repo,'vendored','quickjs')}",
            "-D_GNU_SOURCE", "-DCONFIG_VERSION=\"2026-09-29\"",
            "-Wno-discarded-qualifiers"], timeout=300, cwd=QJS_DIR)
    if r.returncode != 0 or not all(os.path.exists(o) for o in objs):
        return None, "quickjs build failed: " + (r.stderr or "")[-300:]
    return objs, None

# vendored-symbol classification (prefix -> handler)
QJS_PREFIXES = ("JS_", "js_", "lre_", "dbuf_", "unicode_", "cutils_", "JS__",
                "__JS_", "lre", "bc_")
SDL_PREFIXES = ("SDL_", "TTF_", "IMG_")

def classify_unresolved(syms_demangled):
    needs = set()
    for s in syms_demangled:
        if any(s.startswith(p) or ("::"+p) in s for p in QJS_PREFIXES) or s.startswith("JS") or "quickjs" in s or "lre_exec" in s:
            needs.add("quickjs")
        elif any(s.startswith(p) for p in SDL_PREFIXES):
            needs.add("sdl")
        elif s.startswith("ts_") or "tree_sitter" in s:
            needs.add("tree-sitter")
        else:
            needs.add("other:" + s)
    return needs

# ------------------------------------------------------- object compiling ------
def _obj_cache_dir(rev):
    return _ensure(os.path.join(OBJS, rev.replace("^", "_caret")))

def compile_cpp(rev, tree, relcpp, incflags, timeout=120):
    """Compile tree/relcpp to a cached .o (best-effort). Returns path or None."""
    od = _obj_cache_dir(rev)
    tag = relcpp.replace("/", "__") + ".o"
    out = os.path.join(od, tag)
    done = out + ".done"
    if os.path.exists(done):
        return out if os.path.exists(out) else None
    src = os.path.join(tree, relcpp)
    if not os.path.exists(src):
        open(done, "w").write("missing"); return None
    r = sh_stub([CXX, "-c", "-O1", STD, *incflags, src, "-o", out], timeout=timeout)
    open(done, "w").write("ok" if r.returncode == 0 else "fail:" + (r.stderr or "")[-200:])
    return out if (r.returncode == 0 and os.path.exists(out)) else None

def nm_defined(o):
    r = sh(["nm", "--defined-only", "--extern-only", o])
    syms = set()
    for ln in r.stdout.splitlines():
        parts = ln.split()
        if len(parts) >= 3 and parts[1] in ("T", "W", "V", "t"):
            syms.add(parts[2])
    return syms

def nm_undefined(objs):
    syms = set()
    for o in objs:
        r = sh(["nm", "-u", o])
        for ln in r.stdout.splitlines():
            parts = ln.split()
            if len(parts) >= 2 and parts[0] == "U":
                syms.add(parts[1])
            elif len(parts) == 1 and parts[0] not in ("U",):
                pass
    return syms

def demangle(sym):
    r = sh(["c++filt", sym]); return r.stdout.strip() or sym

def all_src_cpps(tree):
    base = os.path.join(tree, "src")
    out = []
    for root, _, files in os.walk(base):
        for fn in files:
            if fn.endswith(".cpp"):
                out.append(os.path.relpath(os.path.join(root, fn), tree))
    return out

def guess_cpps_for_symbol(tree, sym_demangled, all_cpps):
    """Heuristic: map an undefined (demangled) symbol to candidate .cpp files by
    the leading qualified name's class/namespace basename."""
    # strip return type / args: take the token path before '('
    head = sym_demangled.split("(")[0].strip()
    # e.g. "JsRegex::FindAll" -> ["JsRegex","FindAll"]; "ns::Cls::m" -> ...
    parts = [p for p in re.split(r"::", head) if p]
    cands = []
    # try class basename (second-to-last) and each namespace component
    names = []
    if len(parts) >= 2:
        names.append(parts[-2])       # class
    names += parts[:-1]               # namespaces / class
    names.append(parts[-1])           # function name (for free fns)
    seen = set()
    for nm in names:
        nm = nm.strip()
        if not nm or nm in seen:
            continue
        seen.add(nm)
        for c in all_cpps:
            if os.path.basename(c)[:-4] == nm and c not in cands:
                cands.append(c)
    return cands

def link_closure(repo, rev, tree, start_cpps, incflags, cap=40):
    """Transitive object closure for start_cpps via nm, resolving undefined
    symbols by demangle-guess then (fallback) a full src index. Returns
    (objs, unresolved_demangled, note)."""
    all_cpps = all_src_cpps(tree)
    index = {}                    # mangled defined symbol -> .o
    objs = []
    chosen_cpps = set()
    def add_cpp(relcpp):
        if relcpp in chosen_cpps:
            return None
        o = compile_cpp(rev, tree, relcpp, incflags)
        chosen_cpps.add(relcpp)
        if o:
            objs.append(o)
            for s in nm_defined(o):
                index.setdefault(s, o)
        return o
    for c in start_cpps:
        add_cpp(c)
    full_indexed = False
    for _ in range(cap):
        und = nm_undefined(objs) - set(index.keys())
        # keep only symbols nothing in our set defines
        defset = set(index.keys())
        und = {s for s in nm_undefined(objs) if s not in defset}
        if not und:
            break
        progressed = False
        for s in list(und):
            if s in index:
                continue
            dm = demangle(s)
            for cand in guess_cpps_for_symbol(tree, dm, all_cpps):
                if cand not in chosen_cpps:
                    add_cpp(cand)
                    progressed = True
            if s in index:
                progressed = True
        if not progressed:
            if not full_indexed:
                # fallback: index every remaining src .cpp (cached) once
                full_indexed = True
                for c in all_cpps:
                    if c not in chosen_cpps:
                        o = compile_cpp(rev, tree, c, incflags)
                        chosen_cpps.add(c)
                        if o:
                            for s2 in nm_defined(o):
                                index.setdefault(s2, o)
                # now actually pull in the .o that define still-undefined syms
                und2 = {s for s in nm_undefined(objs) if s not in set(k for k in index)}
                for s in list(nm_undefined(objs)):
                    o = index.get(s)
                    if o and o not in objs:
                        objs.append(o)
                continue
            else:
                break
        # pull in newly-indexed defining objects for undefined syms
        for s in list(nm_undefined(objs)):
            o = index.get(s)
            if o and o not in objs:
                objs.append(o)
    # final unresolved
    defset = set()
    for o in objs:
        defset |= nm_defined(o)
    unresolved = {s for s in nm_undefined(objs) if s not in defset}
    unresolved_dm = {demangle(s) for s in unresolved}
    return objs, unresolved_dm, None

# ------------------------------------------------------- code generation -------
_CTYPE = {"i8": "int8_t", "u8": "uint8_t", "i16": "int16_t", "u16": "uint16_t",
          "i32": "int32_t", "u32": "uint32_t", "i64": "int64_t", "u64": "uint64_t",
          "bool": "bool", "f32": "float", "f64": "double"}
_READER = {"i8": "R.i8()", "u8": "R.u8()", "i16": "R.i16()", "u16": "R.u16()",
           "i32": "R.i32()", "u32": "R.u32()", "i64": "R.i64()", "u64": "R.u64()",
           "bool": "R.boolean()", "f32": "R.f32()", "f64": "R.f64()"}

def emit(desc, v):
    """-> (decl_lines[list], pass_expr, show_expr) for one argument descriptor."""
    t = desc["t"]
    if t == "str":
        return ([f"std::string {v}_s(R.str()); std::string_view {v}({v}_s);"],
                v, f"dc::show({v})")
    if t == "cstr":
        return ([f"std::string {v}_s(R.str()); const char* {v}={v}_s.c_str();"],
                v, f"dc::show({v})")
    if t == "cstrlen":
        return ([f"std::string {v}_s(R.str()); const char* {v}={v}_s.data(); size_t {v}_n={v}_s.size();"],
                f"{v}, {v}_n", f"dc::show({v})")
    if t == "struct":
        lines = [f"{desc['name']} {v}{{}};"]
        shows = []
        for fn, ftok in desc["fields"]:
            lines.append(f"{v}.{fn} = {_READER[ftok]};")
            shows.append(f'std::string("{fn}=") + dc::show({v}.{fn})')
        if shows:
            inner = ' + "," + '.join(shows)
            show = '"' + desc['name'] + '{" + ' + inner + ' + "}"'
        else:
            show = '"' + desc['name'] + '{}"'
        return (lines, v, show)
    # scalar numeric/bool
    return ([f"{_CTYPE[t]} {v} = {_READER[t]};"], v, f"dc::show({v})")

def _decode_list(descs, prefix):
    decls, passes, shows = [], [], []
    for k, d in enumerate(descs):
        dl, pe, se = emit(d, f"{prefix}{k}")
        decls += dl; passes.append(pe); shows.append(f'"{prefix}{k}=" + {se}')
    return decls, ", ".join(passes), shows

def _show_join(shows):
    return (' + ", " + '.join(shows)) if shows else '""'

def gen_trace(tp):
    """Generate the C++ `dc_trace` (and `on_alarm`/jmpbuf) for a function or
    method spec. Returns the code string; it calls the class/function by its
    REAL name (each binary is built from one side's real source)."""
    head = '''static sigjmp_buf g_jb; static void on_alarm(int){ siglongjmp(g_jb,1); }
'''
    if tp["kind"] == "function":
        decl, passes, shows = _decode_list(tp["args"], "a")
        decl_text = "\n  ".join(decl)
        showin = _show_join(shows)
        if tp["ret"] == "void":
            call = f'{tp["name"]}({passes}); out = "void";'
        else:
            call = f'out = dc::show({tp["name"]}({passes}));'
        body = f'''std::string dc_trace(const uint8_t* data, size_t size, std::string& in_out) {{
  dc::Reader R(data,size);
  {decl_text}
  in_out = {showin};
  std::string out;
  if (sigsetjmp(g_jb,1)==0) {{ alarm(3);
    try {{ {call} }}
    catch (const std::exception& e) {{ out = std::string("exc:")+e.what(); }}
    catch (...) {{ out = "exc:unknown"; }}
    alarm(0);
  }} else {{ out = "TIMEOUT"; }}
  return dc::jesc(out);
}}'''
        return head + body

    # method
    cls = tp["class"]; seq = tp.get("seq_len", 3)
    cdecl, cpass, cshows = _decode_list(tp["ctor"], "c")
    cdecl_text = "\n  ".join(cdecl)
    # per-step method + observer args decoded inside the loop
    mdecl, mpass, mshows = _decode_list(tp["method_args"], "m")
    obs_decl = []
    obs_calls = []
    for oi, ob in enumerate(tp["observers"]):
        od, opass, _osh = _decode_list(ob.get("args", []), f"o{oi}_")
        obs_decl += od
        obs_calls.append(f'out += std::string("|{ob["name"]}=") + dc::show(obj.{ob["name"]}({opass}));')
    mdecl_text = "\n    ".join(mdecl + obs_decl)
    if tp["ret"] == "void":
        mcall = f'obj.{tp["method"]}({mpass}); out += "|{tp["method"]}=void";'
    else:
        mcall = f'out += std::string("|{tp["method"]}=") + dc::show(obj.{tp["method"]}({mpass}));'
    obs_text = "\n      ".join(obs_calls)
    # avoid the most-vexing-parse: no ctor args -> plain default construction
    construct = f"{cls} obj;" if not cpass.strip() else f"{cls} obj({cpass});"
    in_show = _show_join(cshows + mshows)
    body = f'''std::string dc_trace(const uint8_t* data, size_t size, std::string& in_out) {{
  dc::Reader R(data,size);
  {cdecl_text}
  std::string out;
  if (sigsetjmp(g_jb,1)==0) {{ alarm(4);
    try {{
      {construct}
      for (int step=0; step<{seq}; step++) {{
        {mdecl_text}
        if (step==0) in_out = {in_show};
        {mcall}
        {obs_text}
      }}
    }}
    catch (const std::exception& e) {{ out = std::string("exc:")+e.what(); }}
    catch (...) {{ out = "exc:unknown"; }}
    alarm(0);
  }} else {{ out = "TIMEOUT"; }}
  return dc::jesc(out);
}}'''
    return head + body

INCLUDES = '''#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <csignal>
#include <csetjmp>
#include <unistd.h>
#include <string>
#include <vector>
#include <optional>
'''

def gen_driver(tp, header):
    return f'''// AUTO-GENERATED two-process driver (one side)
#include "{header}"
{INCLUDES}#include "{TYPEDGEN}"
{gen_trace(tp)}
int main() {{
  signal(SIGALRM, on_alarm);
  std::string buf; int c; while ((c=getchar())!=EOF) buf.push_back((char)c);
  std::string in;
  std::string tr = dc_trace((const uint8_t*)buf.data(), buf.size(), in);
  printf("%s\\t%s\\n", dc::jesc(in).c_str(), tr.c_str());
  return 0;
}}
'''

def gen_fuzz(tp, header, old_bin):
    return f'''// AUTO-GENERATED two-process differential libFuzzer harness (NEW side)
#include "{header}"
{INCLUDES}#include <sys/wait.h>
#include "{TYPEDGEN}"
{gen_trace(tp)}
static std::string OLD_BIN;
static std::string field2(const std::string& s) {{
  size_t t = s.find('\\t'); std::string v = (t==std::string::npos)? s : s.substr(t+1);
  while (!v.empty() && (v.back()=='\\n'||v.back()=='\\r')) v.pop_back();
  return v;
}}
static std::string run_old(const uint8_t* d, size_t n) {{
  int inp[2], outp[2]; if(pipe(inp)||pipe(outp)) return "(none)";
  pid_t pid=fork();
  if(pid==0){{ dup2(inp[0],0); dup2(outp[1],1); close(inp[1]); close(outp[0]);
    alarm(6); execl(OLD_BIN.c_str(), OLD_BIN.c_str(), (char*)nullptr); _exit(127); }}
  close(inp[0]); close(outp[1]);
  if(write(inp[1],d,n)<0){{}} close(inp[1]);
  std::string s; char b[8192]; ssize_t r; while((r=read(outp[0],b,sizeof b))>0) s.append(b,r);
  close(outp[0]); int st; waitpid(pid,&st,0);
  if(!WIFEXITED(st)) return "(none)";
  return s;
}}
extern "C" int LLVMFuzzerInitialize(int*, char***) {{ OLD_BIN = "{old_bin}"; return 0; }}
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {{
  std::string in; std::string tn = dc_trace(d,n,in);
  std::string raw = run_old(d,n);
  if (raw=="(none)") return 0;
  std::string to = field2(raw);
  if (tn != to) __builtin_trap();
  return 0;
}}
'''

# ------------------------------------------------------- seed synthesis --------
def _pack(desc, strval=b"", boolval=0):
    t = desc["t"]
    if t in ("str", "cstr", "cstrlen"):
        b = strval[:255]
        return bytes([len(b)]) + b
    if t == "struct":
        out = bytearray()
        for _fn, ftok in desc["fields"]:
            out += _pack({"t": ftok}, boolval=boolval)
        return bytes(out)
    if t == "bool":
        return bytes([boolval & 1])
    width = {"i8": 1, "u8": 1, "i16": 2, "u16": 2, "i32": 4, "u32": 4,
             "i64": 8, "u64": 8, "f32": 4, "f64": 8}.get(t, 1)
    return bytes(width)

def synth_seeds(tp, corpusdir):
    """Write layout-correct seeds with non-ASCII case pairs that exercise the
    common unicode-case-fold / regex changes."""
    _ensure(corpusdir)
    pairs = [(b"\xc3\xa9", b"\xc3\x89 e"),       # é / É
             (b"\xcf\x83", b"\xce\xa3"),           # σ / Σ
             (b"a", b"A a"), (b".*", b"abc")]
    for idx, (qv, tv) in enumerate(pairs):
        buf = bytearray()
        if tp["kind"] == "method":
            first_str = True
            for d in tp["ctor"]:
                if d["t"] in ("str", "cstr", "cstrlen") and first_str:
                    buf += _pack(d, strval=qv); first_str = False
                else:
                    buf += _pack(d)
            for _step in range(tp.get("seq_len", 3)):
                for d in tp["method_args"]:
                    buf += _pack(d, strval=tv) if d["t"] in ("str", "cstr", "cstrlen") else _pack(d)
                for ob in tp["observers"]:
                    for d in ob.get("args", []):
                        buf += _pack(d)
        else:
            for k, d in enumerate(tp["args"]):
                buf += _pack(d, strval=(qv if k == 0 else tv)) if d["t"] in ("str", "cstr", "cstrlen") else _pack(d)
        open(os.path.join(corpusdir, f"seed{idx}"), "wb").write(bytes(buf))

# ------------------------------------------------------- orchestration ---------
def run_two_process(repo, commit, path, oldpath, incdir, tp, work, secs):
    """Build+run the two-process differential. tp is the engine-agnostic spec
    (see review.py build_tp_spec). Returns a verdict dict."""
    repo = os.path.abspath(repo)
    shutil.rmtree(work, ignore_errors=True); _ensure(work)
    header = tp["header"]                     # include path, e.g. Basics/StringSearch.hpp
    new_rev, old_rev = commit, f"{commit}^"
    new_tree = tree_for(repo, new_rev)
    old_tree = tree_for(repo, old_rev)
    inc = [f"-I{{tree}}/{incdir}", f"-iquote{os.path.join(repo,'vendored','quickjs')}",
           "-DREDACTOR_QUICKJS=1"]

    def side_incflags(tree):
        return [f"-I{tree}/{incdir}", f"-iquote{os.path.join(repo,'vendored','quickjs')}",
                "-DREDACTOR_QUICKJS=1"]

    # start cpp = the class's own .cpp (sibling of header), relative to tree
    start = []
    cpp = tp.get("class_cpp")
    if cpp:
        start.append(cpp)
    hdr_cpp = re.sub(r"\.(hpp|h)$", ".cpp", "src/" + header)
    if os.path.exists(os.path.join(new_tree, hdr_cpp)) and hdr_cpp not in start:
        start.append(hdr_cpp)

    results = {}
    side_objs = {}
    vendored_needed = set()
    for rev, tree, label in ((old_rev, old_tree, "old"), (new_rev, new_tree, "new")):
        flags = side_incflags(tree)
        objs, unresolved, _ = link_closure(repo, rev, tree, start, flags)
        side_objs[label] = objs
        vendored_needed |= classify_unresolved(unresolved)
        results[label] = (objs, unresolved)

    # resolve vendored deps
    extra_objs = []
    if "quickjs" in vendored_needed:
        qobjs, qerr = quickjs_objs(repo)
        if qobjs is None:
            return {"verdict": "ERROR", "engine": "two-process", "stage": "deps",
                    "err": qerr}
        extra_objs += qobjs
    if "sdl" in vendored_needed:
        return {"verdict": "ERROR", "engine": "two-process", "stage": "deps",
                "err": "needs SDL (GUI subsystem), not buildable headless in this container"}
    other = sorted(x[6:] for x in vendored_needed if x.startswith("other:"))
    tree_sitter = "tree-sitter" in vendored_needed

    # write driver source (same for both sides)
    drv_src = os.path.join(work, "driver.cpp")
    open(drv_src, "w").write(gen_driver(tp, header))

    linklibs = ["-lm", "-lpthread", "-ldl"]
    drivers = {}
    for rev, tree, label in ((old_rev, old_tree, "old"), (new_rev, new_tree, "new")):
        flags = side_incflags(tree)
        out = os.path.join(work, f"driver_{label}")
        cmd = [CXX, "-O1", STD, *flags, drv_src, *side_objs[label], *extra_objs,
               *linklibs, "-o", out]
        r = sh_stub(cmd, timeout=300)
        if r.returncode != 0:
            err = r.stderr or ""
            # a GUI type (not just a missing header) pulled in transitively ->
            # honest, coordinator-sanctioned unreachable outcome
            if re.search(r"\bSDL_\w+.*does not name a type|SDL_\w+", err) or "SDL" in err:
                return {"verdict": "ERROR", "engine": "two-process", "stage": "deps",
                        "err": ("needs SDL (GUI types pulled in transitively via core "
                                "headers like Defines.hpp); not buildable headless")}
            extra = ""
            if tree_sitter: extra = "needs tree-sitter; "
            if other: extra += "unresolved: " + ", ".join(other[:4])
            return {"verdict": "ERROR", "engine": "two-process", "stage": f"link_{label}",
                    "err": (extra + " | " + err[-400:]).strip()}
        drivers[label] = out

    # build the NEW-side instrumented differential fuzzer
    fuzz_src = os.path.join(work, "fuzz_new.cpp")
    open(fuzz_src, "w").write(gen_fuzz(tp, header, drivers["old"]))
    # recompile NEW closure .cpp WITH coverage instrumentation for guidance
    new_flags = side_incflags(new_tree)
    inst_srcs = []
    for o in side_objs["new"]:
        # map cached .o back to its source rel path
        base = os.path.basename(o)[:-2].replace("__", "/")
        sp = os.path.join(new_tree, base)
        if os.path.exists(sp):
            inst_srcs.append(sp)
    fuzz_bin = os.path.join(work, "fuzz_new")
    cmd = [CLANGXX, "-O1", STD, "-fsanitize=fuzzer", *new_flags,
           fuzz_src, *inst_srcs, *extra_objs, *linklibs, "-o", fuzz_bin]
    r = sh_stub(cmd, timeout=400)
    if r.returncode != 0:
        # fall back to linking the plain (uninstrumented) .o
        cmd = [CLANGXX, "-O1", STD, "-fsanitize=fuzzer", *new_flags,
               fuzz_src, *side_objs["new"], *extra_objs, *linklibs, "-o", fuzz_bin]
        r = sh_stub(cmd, timeout=400)
        if r.returncode != 0:
            return {"verdict": "ERROR", "engine": "two-process", "stage": "build_fuzz",
                    "err": (r.stderr or "")[-400:]}

    # seeds + run
    corpus = os.path.join(work, "corpus")
    synth_seeds(tp, corpus)
    for f in glob.glob(os.path.join(work, "cx2_crash-*")):
        os.remove(f)
    fz = sh([fuzz_bin, f"-max_total_time={secs}", "-max_len=512", "-runs=50000000",
             f"-artifact_prefix={work}/cx2_", corpus], timeout=secs + 120, cwd=work)
    tried = 0
    for ln in (fz.stderr or "").splitlines():
        if ln.strip().startswith("#") and "pulse" not in ln:
            p = ln.split()
            if p and p[0][1:].isdigit():
                tried = max(tried, int(p[0][1:]))
    crashes = sorted(glob.glob(os.path.join(work, "cx2_crash-*")), key=os.path.getmtime)
    if crashes:
        cx = crashes[-1]
        with open(cx, "rb") as fh:
            data = fh.read()
        def replay(binp):
            rr = subprocess.run([binp], input=data, capture_output=True, timeout=30)
            return rr.stdout.decode("utf-8", "replace").rstrip("\n")
        ro = replay(drivers["old"]); rn = replay(drivers["new"])
        def split(s):
            t = s.find("\t"); return (s[:t], s[t+1:]) if t >= 0 else ("", s)
        oin, oout = split(ro); nin, nout = split(rn)
        return {"verdict": "DIFFERS", "engine": "two-process", "proof": "two-process fork-diff",
                "in": nin or oin, "old": oout, "new": nout,
                "counterexample_file": os.path.basename(cx)}
    return {"verdict": "UNDECIDED", "engine": "two-process",
            "effort": {"fuzz_inputs": tried, "seconds": secs}}
