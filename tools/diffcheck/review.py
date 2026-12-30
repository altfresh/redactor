#!/usr/bin/env python3
"""review.py REPO COMMIT [--secs N] [--out report.json] [--html report.html]
                         [--incdir DIR] [--only-file PATH ...] [--libclang PATH]

Automated differential code review for one git commit.

Pipeline (see DESIGN.md):
  1. git diff COMMIT^ COMMIT --unified=0  -> changed C/C++ files + new-file line ranges.
  2. libclang-parse each changed file at the NEW rev; find FUNCTION/METHOD definitions
     whose line range overlaps a changed range. Extract qualified name, param types,
     return type. Confirm the same qualified name + compatible signature exists at
     COMMIT^ (so old/new line up). Map the signature to diffcheck decoder tokens.
  3. For each harnessable function, write a SPEC.json and run `run.py SPEC --secs N`.
  4. Emit a folded JSON report + a self-contained report.html.

Per-function outcome:
  DIFFERS / PROVEN_SAME / UNDECIDED / ERROR  -- from the engine (run.py)
  cannot_diff                                -- new/removed/renamed/signature-changed
  skipped                                    -- a param/return type the harness can't feed

"functions a human still needs to read" = DIFFERS + UNDECIDED + cannot_diff
(the fold hides PROVEN_SAME; skipped ones were never diffable).
"""
import sys, os, re, json, html, subprocess, tempfile, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
CXX_EXT = (".cpp", ".hpp", ".h", ".cc", ".cxx", ".hh")

# ---------------------------------------------------------------- libclang ----
import clang.cindex as CI

# A libclang newer than its Python bindings reports cursor and type kinds the
# bindings never registered (libclang 18 has attribute cursors, such as 437,
# that the newest `libclang` package on PyPI, 18.1.1, lacks), and reading
# `.kind` then raises ValueError. An unknown kind is never one this reviews,
# so it reads as None and the walk goes on past it.
def _kind_or_none(prop):
    def get(self):
        try:
            return prop.fget(self)
        except ValueError:
            return None
    return property(get)

CI.Cursor.kind = _kind_or_none(CI.Cursor.kind)
CI.Type.kind = _kind_or_none(CI.Type.kind)

def _find_libclang(explicit=None):
    cands = []
    if explicit: cands.append(explicit)
    cands += [
        "/usr/lib/llvm-18/lib/libclang.so.1",
        "/usr/lib/llvm-18/lib/libclang-18.so.1",
        "/usr/lib/x86_64-linux-gnu/libclang-18.so.1",
        "/usr/lib/llvm-17/lib/libclang.so.1",
    ]
    for c in cands:
        if c and os.path.exists(c):
            return c
    # last resort: glob
    import glob
    for pat in ("/usr/lib/llvm-*/lib/libclang*.so*", "/usr/lib/**/libclang*.so*"):
        g = sorted(glob.glob(pat, recursive=True))
        if g:
            return g[0]
    return None

# ---------------------------------------------------------------- git ----------
def git(repo, *args):
    return subprocess.check_output(["git", "-C", repo, *args]).decode("utf-8", "replace")

def changed_files(repo, commit):
    """Return list of dicts {status, new, old} for C/C++ files (status A/M/R; D skipped)."""
    out = git(repo, "diff", "--name-status", "-M", f"{commit}^", commit)
    files = []
    for line in out.splitlines():
        parts = line.split("\t")
        st = parts[0]
        if st.startswith("R"):
            old, new = parts[1], parts[2]
        elif st.startswith("C"):          # copy
            old, new = parts[1], parts[2]
        else:
            old = parts[1] if st != "A" else None
            new = parts[1]
        if st.startswith("D"):
            continue
        if not new.endswith(CXX_EXT):
            continue
        files.append({"status": st, "new": new, "old": old})
    return files

HUNK = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")

def changed_line_ranges(repo, commit, path):
    """New-file line ranges touched by the diff for `path`. List of (lo, hi) inclusive."""
    out = subprocess.run(
        ["git", "-C", repo, "diff", "--unified=0", "--no-color", f"{commit}^", commit, "--", path],
        capture_output=True, text=True).stdout
    ranges = []
    for line in out.splitlines():
        m = HUNK.match(line)
        if not m:
            continue
        start = int(m.group(1))
        count = int(m.group(2)) if m.group(2) is not None else 1
        if count == 0:
            # pure deletion: the removed code sat between new-file lines start..start+1
            ranges.append((start, start + 1))
        else:
            ranges.append((start, start + count - 1))
    return ranges

def has_path(repo, rev, path):
    return subprocess.run(["git", "-C", repo, "cat-file", "-e", f"{rev}:{path}"],
                          capture_output=True).returncode == 0

def materialize(repo, rev, dirs, dest):
    """Export the given top-level dirs of `rev` into `dest` (exact blob content, so
    line numbers match git). Returns dest. Missing dirs are skipped."""
    os.makedirs(dest, exist_ok=True)
    for d in dirs:
        if not has_path(repo, rev, d):
            continue
        p = subprocess.Popen(["git", "-C", repo, "archive", rev, d], stdout=subprocess.PIPE)
        subprocess.run(["tar", "-x", "-C", dest], stdin=p.stdout)
        p.wait()
    return dest

# ------------------------------------------------------- type -> token --------
SCALAR = {
    "bool": "bool",
    "char": "i8", "signed char": "i8",
    "unsigned char": "u8",
    "short": "i16", "short int": "i16",
    "unsigned short": "u16", "unsigned short int": "u16",
    "int": "i32",
    "unsigned int": "u32", "unsigned": "u32",
    "long": "i64", "long int": "i64",
    "unsigned long": "u64", "unsigned long int": "u64",
    "long long": "i64", "long long int": "i64",
    "unsigned long long": "u64", "unsigned long long int": "u64",
    "float": "f32", "double": "f64",
}
SV = "std::basic_string_view<char>"

def _base(spelling):
    return spelling.replace("const ", "").replace("volatile ", "").strip()

def _norm_sp(spelling):
    """Normalise a written type spelling so old/new compare stably (whitespace,
    pointer/ref spacing). Used only for the old<->new 'does it line up' check,
    never for decoder-token mapping (that uses the canonical type)."""
    s = re.sub(r"\s+", " ", spelling).strip()
    s = s.replace(" *", "*").replace(" &", "&").replace("* ", "*").replace("& ", "&")
    return s

def param_token(t):
    """(token, None) if feedable, else (None, reason)."""
    C = t.get_canonical()
    k = C.kind
    if k in (CI.TypeKind.LVALUEREFERENCE, CI.TypeKind.RVALUEREFERENCE):
        pointee = C.get_pointee()
        pc = pointee.get_canonical()
        if pc.spelling.startswith(SV):
            if pointee.is_const_qualified():
                return "str", None
            return None, f"non-const `{t.spelling}` (mutating ref) unsupported"
        return None, f"reference param `{t.spelling}` unsupported"
    if k == CI.TypeKind.POINTER:
        pointee = C.get_pointee()
        pc = pointee.get_canonical()
        if pc.kind == CI.TypeKind.CHAR_S and pointee.is_const_qualified():
            return "cstr", None
        return None, f"pointer param `{t.spelling}` unsupported"
    s = C.spelling
    if s.startswith(SV):
        return "str", None
    base = _base(s)
    if base in SCALAR:
        return SCALAR[base], None
    return None, f"param type `{t.spelling}` unsupported"

SIGNED = {"char", "signed char", "short", "short int", "int",
          "long", "long int", "long long", "long long int"}
UNSIGNED = {"unsigned char", "unsigned short", "unsigned short int",
            "unsigned int", "unsigned", "unsigned long", "unsigned long int",
            "unsigned long long", "unsigned long long int"}

def ret_kind(t):
    C = t.get_canonical()
    s = C.spelling
    if C.kind == CI.TypeKind.VOID or s == "void":
        return None, "void return (nothing to compare)"
    if s.startswith(SV):
        return "str", None
    if s.startswith("std::basic_string<char"):
        return "str", None
    if "vector<" in s and "pair<" in s:
        return "vecpair", None
    base = _base(s)
    if base == "bool":
        return "bool", None
    if base == "float":
        return "f32", None
    if base == "double":
        return "f64", None
    if base in SIGNED:
        return "int", None
    if base in UNSIGNED:
        return "uint", None
    return None, f"return type `{t.spelling}` unsupported"

def param_tokens(cursor):
    """Map a cursor's parameters to decoder tokens, applying the
    (const char*, size_t)->cstrlen pairing. (tokens, None) or (None, reason)."""
    raw = []
    for a in cursor.get_arguments():
        tok, why = param_token(a.type)
        if tok is None:
            return None, why
        raw.append(tok)
    args, i = [], 0
    while i < len(raw):
        if raw[i] == "cstr" and i + 1 < len(raw) and raw[i + 1] == "u64":
            args.append("cstrlen"); i += 2
        else:
            args.append(raw[i]); i += 1
    return args, None

def method_ret(cursor):
    """Return kind for a method: like ret_kind but 'void' is allowed."""
    C = cursor.result_type.get_canonical()
    if C.kind == CI.TypeKind.VOID or C.spelling == "void":
        return "void", None
    return ret_kind(cursor.result_type)

def sig_tokens(cursor):
    """Map a (free/static) function cursor to (arg_tokens, ret, reason)."""
    args, why = param_tokens(cursor)
    if args is None:
        return None, None, why
    ret, why = ret_kind(cursor.result_type)
    if ret is None:
        return None, None, why
    return args, ret, None

# ----------------------------------------------------- parse a file at a rev --
def qualname(c):
    parts, p = [], c
    while p is not None and p.kind != CI.CursorKind.TRANSLATION_UNIT:
        if p.kind == CI.CursorKind.NAMESPACE and not p.spelling:
            return None               # anonymous namespace -> unaddressable
        if p.spelling:
            parts.append(p.spelling)
        p = p.semantic_parent
    return "::".join(reversed(parts)) if parts else None

FUNC_KINDS = (CI.CursorKind.FUNCTION_DECL, CI.CursorKind.CXX_METHOD,
              CI.CursorKind.FUNCTION_TEMPLATE, CI.CursorKind.CONVERSION_FUNCTION,
              CI.CursorKind.CONSTRUCTOR)

MISSING_RE = re.compile(r"'([^']+)' file not found")

def _parse_with_stubs(f, args, stubdir, max_stubs=60):
    """Parse `f`; whenever a third-party/system header is fatally missing, drop an
    empty stub for it and re-parse. This keeps a missing <SDL3/SDL.h> (etc.) from
    halting translation before the internal typedef headers register, so param /
    return types still resolve. Stubs only affect types we don't harness anyway."""
    idx = CI.Index.create()
    for _ in range(max_stubs):
        tu = idx.parse(f, args=args,
                       options=CI.TranslationUnit.PARSE_DETAILED_PROCESSING_RECORD)
        missing = None
        for d in tu.diagnostics:
            if d.severity >= 4:            # fatal
                m = MISSING_RE.search(d.spelling)
                if m:
                    missing = m.group(1); break
        if missing is None:
            return tu
        stub = os.path.join(stubdir, missing)
        os.makedirs(os.path.dirname(stub), exist_ok=True)
        if not os.path.exists(stub):
            open(stub, "w").close()
        else:
            return tu                      # can't make progress
    return tu

def parse_functions(tree, path, incdir, stubdir):
    """Return list of function-definition records in `path` within materialized
    tree `tree`, or None if the file is absent there."""
    f = os.path.join(tree, path)
    if not os.path.exists(f):
        return None
    args = ["-x", "c++", "-std=c++20", "-ferror-limit=0",
            f"-isystem{stubdir}",
            f"-I{tree}/{incdir}",
            f"-I{tree}/{os.path.dirname(path)}",
            f"-I{tree}"]
    tu = _parse_with_stubs(f, args, stubdir)
    recs = []
    for c in tu.cursor.walk_preorder():
        if c.kind not in FUNC_KINDS:
            continue
        if not c.is_definition():
            continue
        if not (c.location.file and _same(c.location.file.name, f)):
            continue
        name = qualname(c)
        if not name:
            continue
        is_tmpl = c.kind == CI.CursorKind.FUNCTION_TEMPLATE
        parent = c.semantic_parent
        is_member = parent is not None and parent.kind in (
            CI.CursorKind.CLASS_DECL, CI.CursorKind.STRUCT_DECL,
            CI.CursorKind.CLASS_TEMPLATE)
        is_ctor = c.kind == CI.CursorKind.CONSTRUCTOR
        is_cxx_method = c.kind == CI.CursorKind.CXX_METHOD
        is_conversion = c.kind == CI.CursorKind.CONVERSION_FUNCTION
        nonstatic_member = is_member and (
            (is_cxx_method and not c.is_static_method()) or is_ctor or is_conversion)
        parent_is_template = is_member and parent.kind == CI.CursorKind.CLASS_TEMPLATE
        params = [a.type.get_canonical().spelling for a in c.get_arguments()]
        wparams = [_norm_sp(a.type.spelling) for a in c.get_arguments()]
        recs.append({
            "name": name,
            "spelling": c.spelling,
            "params": params,
            "wparams": wparams,
            "wret": _norm_sp(c.result_type.spelling),
            "ret_spelling": c.result_type.spelling,
            "lo": c.extent.start.line, "hi": c.extent.end.line,
            "is_template": is_tmpl,
            "nonstatic_member": nonstatic_member,
            "is_ctor": is_ctor,
            "is_conversion": is_conversion,
            "is_const": bool(is_cxx_method and c.is_const_method()),
            "is_public": c.access_specifier == CI.AccessSpecifier.PUBLIC,
            "parent_is_template": parent_is_template,
            "classname": qualname(parent) if is_member else None,
            "cursor": c,
        })
    return recs

def _same(a, b):
    try:
        return os.path.samefile(a, b)
    except OSError:
        return os.path.abspath(a) == os.path.abspath(b)

def overlaps(lo, hi, ranges):
    return any(not (hi < r0 or lo > r1) for (r0, r1) in ranges)

# ----------------------------------------------------------- run one spec -----
def run_spec(spec, workroot, idx, tag, secs):
    work = os.path.join(workroot, f"{idx:02d}_" + re.sub(r"[^A-Za-z0-9]+", "_", tag))
    spec = dict(spec, work=work)
    spec_path = os.path.join(workroot, f"spec_{idx:02d}.json")
    os.makedirs(workroot, exist_ok=True)
    with open(spec_path, "w") as f:
        json.dump(spec, f)
    try:
        r = subprocess.run([sys.executable, os.path.join(HERE, "run.py"), spec_path,
                            "--secs", str(secs)],
                           capture_output=True, text=True, timeout=secs + 240)
    except subprocess.TimeoutExpired:
        return {"verdict": "ERROR", "stage": "timeout", "err": f"run.py exceeded {secs+240}s"}
    line = None
    for ln in reversed(r.stdout.splitlines()):
        ln = ln.strip()
        if ln.startswith("{"):
            line = ln; break
    if line is None:
        return {"verdict": "ERROR", "stage": "run", "err": (r.stderr or r.stdout)[-600:]}
    try:
        return json.loads(line)
    except Exception:
        return {"verdict": "ERROR", "stage": "parse", "err": line[-600:]}

# ----------------------------------------------- method-spec generation -------
def _old_has(old_index, qual, wparams, wret=None):
    """Does the old rev have a definition `qual` whose written signature matches?
    wret=None matches on params only (ctors have no meaningful return spelling)."""
    for (op, oret) in old_index.get(qual, []):
        if tuple(op) == tuple(wparams) and (wret is None or oret == wret):
            return True
    return False

def discover_ctor(members, classname, old_index):
    """Pick a usable public constructor present at BOTH revs.
    Returns (ctor_tokens, None) or (None, reason)."""
    ctors = [m for m in members if m["is_ctor"] and m["is_public"]]
    usable = []
    for m in ctors:
        toks, _ = param_tokens(m["cursor"])
        if toks is None:
            continue
        if not _old_has(old_index, m["name"], m["wparams"]):   # ctor must exist at old too
            continue
        usable.append((toks, m))
    if usable:
        usable.sort(key=lambda t: len(t[0]))      # prefer fewest args (default first)
        return usable[0][0], None
    if not ctors:
        return [], None            # no user-declared ctor -> try implicit default ()
    return None, "no harnessable constructor present at both revs"

def discover_observers(members, driven_qual, old_index, limit=6):
    """Public const methods usable as state readers, present at both revs."""
    obs = []
    for m in members:
        if m["is_ctor"] or not m["is_const"] or not m["is_public"]:
            continue
        if m["name"] == driven_qual:
            continue
        if m["spelling"].startswith("operator"):
            continue
        toks, _ = param_tokens(m["cursor"])
        if toks is None:
            continue
        ret, _ = ret_kind(m["cursor"].result_type)   # observers must return a value
        if ret is None:
            continue
        if not _old_has(old_index, m["name"], m["wparams"], m["wret"]):
            continue
        obs.append((len(toks), {"name": m["spelling"], "args": toks, "ret": ret}))
    obs.sort(key=lambda t: t[0])                      # prefer zero-arg getters
    # de-dup by observer name (keep first / simplest overload)
    seen, out = set(), []
    for _, o in obs:
        if o["name"] in seen:
            continue
        seen.add(o["name"]); out.append(o)
        if len(out) >= limit:
            break
    return out

def build_method_spec(repo, commit, path, oldpath, incdir, rec, members, old_index):
    """Produce (spec, note, None) for a changed non-static method/ctor, or
    (None, None, skip_reason)."""
    if rec["parent_is_template"]:
        return None, None, "method of class template unsupported"
    if rec.get("is_conversion"):
        return None, None, "conversion operator unsupported"
    classname = rec["classname"]
    base = {"repo": repo, "kind": "method", "class": classname, "incdir": incdir,
            "old": {"rev": f"{commit}^", "file": oldpath},
            "new": {"rev": commit, "file": path}}

    if rec["is_ctor"]:
        # the constructor itself changed -> construct with its args, drive a method
        ctor_tokens, why = param_tokens(rec["cursor"])
        if ctor_tokens is None:
            return None, None, f"constructor params not harnessable: {why}"
        if not _old_has(old_index, rec["name"], rec["wparams"]):
            return None, "cannot_diff", "constructor signature changed between revs"
        driven = _pick_driver(members, old_index)
        if driven is None:
            return None, None, "no harnessable method/observer to exercise after constructor change"
        dname, dargs, dret, dconst = driven
        observers = discover_observers(members, dname, old_index)
        if dret == "void" and not observers:
            return None, None, "no observable state (void driver, no observers)"
        spec = dict(base, ctor_args=ctor_tokens, method=dname, method_args=dargs,
                    ret=dret, observers=observers, seq_len=(1 if dconst else 8))
        return spec, f"method (ctor change; drives {dname})", None

    # a non-static method changed
    margs, why = param_tokens(rec["cursor"])
    if margs is None:
        return None, None, f"method params not harnessable: {why}"
    mret, why = method_ret(rec["cursor"])
    if mret is None:
        return None, None, f"method return not harnessable: {why}"
    if not _old_has(old_index, rec["name"], rec["wparams"], rec["wret"]):
        return None, "cannot_diff", "method signature changed between revs"
    ctor_tokens, why = discover_ctor(members, classname, old_index)
    if ctor_tokens is None:
        return None, None, why
    mname = rec["spelling"]
    observers = discover_observers(members, mname, old_index)
    if mret == "void" and not observers:
        return None, None, "no observable state (void method, no observers)"
    spec = dict(base, ctor_args=ctor_tokens, method=mname, method_args=margs,
                ret=mret, observers=observers, seq_len=(1 if rec["is_const"] else 8))
    return spec, "method", None

def _pick_driver(members, old_index):
    """Choose a method to drive when only the constructor changed: prefer a public
    non-const mutator with harnessable args; else a public const observer."""
    cands = []
    for m in members:
        if m["is_ctor"] or not m["is_public"]:
            continue
        if m["cursor"].kind != CI.CursorKind.CXX_METHOD or m["cursor"].is_static_method():
            continue
        if m["spelling"].startswith("operator"):
            continue
        toks, _ = param_tokens(m["cursor"])
        if toks is None:
            continue
        ret, _ = method_ret(m["cursor"])
        if ret is None:
            continue
        if not _old_has(old_index, m["name"], m["wparams"], m["wret"]):
            continue
        # prefer mutators (non-const), then fewer args
        cands.append(((0 if not m["is_const"] else 1, len(toks)),
                      (m["spelling"], toks, ret, m["is_const"])))
    if not cands:
        return None
    cands.sort(key=lambda t: t[0])
    return cands[0][1]

# ============================================================ two-process =====
# When the one-TU build fails (heavy deps / split .hpp+.cpp) or a ctor takes a
# simple struct, we fall back to twoproc.py. These helpers build the engine-
# agnostic "tp spec" it consumes. tp descriptors are JSON: {"t":"str"|...} or
# {"t":"struct","name":...,"fields":[[name,tok],...]}.
import twoproc

def tp_param(t):
    """Two-process arg descriptor: scalar/str/cstr like one-TU, PLUS a simple
    struct (by value or const-ref) whose public fields are all scalars."""
    tok, _ = param_token(t)
    if tok is not None:
        return {"t": tok}, None
    C = t.get_canonical()
    rec = None
    if C.kind == CI.TypeKind.RECORD:
        rec = C
    elif C.kind == CI.TypeKind.LVALUEREFERENCE:
        p = C.get_pointee()
        if p.is_const_qualified() and p.get_canonical().kind == CI.TypeKind.RECORD:
            rec = p.get_canonical()
    if rec is None:
        return None, f"param type `{t.spelling}` unsupported"
    decl = rec.get_declaration()
    fields = []
    for ch in decl.get_children():
        if ch.kind != CI.CursorKind.FIELD_DECL:
            continue
        if ch.access_specifier not in (CI.AccessSpecifier.PUBLIC, CI.AccessSpecifier.INVALID):
            return None, f"struct `{rec.spelling}` has non-public fields"
        ftok, _ = param_token(ch.type)
        if ftok is None or ftok in ("str", "cstr", "cstrlen"):
            return None, f"struct field `{ch.spelling}` not a simple scalar"
        fields.append([ch.spelling, ftok])
    if not fields:
        return None, f"struct `{rec.spelling}` has no simple fields"
    name = qualname(decl) or _norm_sp(rec.spelling)
    return {"t": "struct", "name": name, "fields": fields}, None

def tp_args(cursor):
    descs = []
    for a in cursor.get_arguments():
        d, why = tp_param(a.type)
        if d is None:
            return None, why
        descs.append(d)
    out, i = [], 0
    while i < len(descs):
        if descs[i].get("t") == "cstr" and i + 1 < len(descs) and descs[i + 1].get("t") == "u64":
            out.append({"t": "cstrlen"}); i += 2
        else:
            out.append(descs[i]); i += 1
    return out, None

def tp_ret(cursor):
    """Returns ('void'|'value', None) if the method's return is dc::show-able."""
    C = cursor.result_type.get_canonical()
    if C.kind == CI.TypeKind.VOID:
        return "void", None
    cc = C
    if C.kind in (CI.TypeKind.LVALUEREFERENCE, CI.TypeKind.RVALUEREFERENCE):
        cc = C.get_pointee().get_canonical()
    s = cc.spelling
    if s.startswith(SV) or s.startswith("std::basic_string<char"):
        return "value", None
    if "vector<" in s and "pair<" in s:
        return "value", None
    if cc.kind == CI.TypeKind.POINTER and cc.get_pointee().get_canonical().kind == CI.TypeKind.CHAR_S:
        return "value", None
    base = _base(cc.spelling)
    if base in SIGNED or base in UNSIGNED or base in ("bool", "float", "double"):
        return "value", None
    return None, f"return type `{cursor.result_type.spelling}` not showable"

def members_from_cursor(cls_cur):
    out = []
    for ch in cls_cur.get_children():
        if ch.kind not in (CI.CursorKind.CXX_METHOD, CI.CursorKind.CONSTRUCTOR):
            continue
        is_cxx = ch.kind == CI.CursorKind.CXX_METHOD
        out.append({
            "spelling": ch.spelling,
            "is_ctor": ch.kind == CI.CursorKind.CONSTRUCTOR,
            "is_const": bool(is_cxx and ch.is_const_method()),
            "is_static": bool(is_cxx and ch.is_static_method()),
            "is_public": ch.access_specifier == CI.AccessSpecifier.PUBLIC,
            "cursor": ch,
            "wparams": [_norm_sp(a.type.spelling) for a in ch.get_arguments()],
            "wret": _norm_sp(ch.result_type.spelling),
        })
    return out

def collect_class_api(tree, header_rel, classname, incdir, stubdir):
    f = os.path.join(tree, header_rel)
    if not os.path.exists(f):
        return None
    args = ["-x", "c++", STD_FLAG, "-ferror-limit=0", f"-isystem{stubdir}",
            f"-I{tree}/{incdir}", f"-I{tree}/{os.path.dirname(header_rel)}", f"-I{tree}"]
    tu = _parse_with_stubs(f, args, stubdir)
    for c in tu.cursor.walk_preorder():
        if c.kind in (CI.CursorKind.CLASS_DECL, CI.CursorKind.STRUCT_DECL) and c.is_definition():
            if qualname(c) == classname and c.location.file and _same(c.location.file.name, f):
                return members_from_cursor(c)
    return None

def _old_sig_index(old_members):
    idx, ctors = {}, []
    for m in old_members or []:
        idx.setdefault(m["spelling"], set()).add((tuple(m["wparams"]), m["wret"]))
        if m["is_ctor"]:
            ctors.append(tuple(m["wparams"]))
    return idx, ctors

def discover_tp_ctor(new_members, old_ctor_sets, have_old):
    ctors = [m for m in new_members if m["is_ctor"] and m["is_public"]]
    usable = []
    for m in ctors:
        descs, _ = tp_args(m["cursor"])
        if descs is None:
            continue
        if have_old and tuple(m["wparams"]) not in old_ctor_sets:
            continue
        usable.append((descs, len(descs)))
    if usable:
        usable.sort(key=lambda t: t[1])
        return usable[0][0], None
    if not ctors:
        return [], None                 # implicit default ctor
    return None, "no two-process-harnessable constructor at both revs"

def discover_tp_observers(new_members, driven, old_idx, have_old, limit=6):
    obs = []
    for m in new_members:
        if m["is_ctor"] or not m["is_const"] or not m["is_public"]:
            continue
        if m["spelling"] == driven or m["spelling"].startswith("operator"):
            continue
        descs, _ = tp_args(m["cursor"])
        if descs is None:
            continue
        rk, _ = tp_ret(m["cursor"])
        if rk != "value":
            continue
        if have_old and (tuple(m["wparams"]), m["wret"]) not in old_idx.get(m["spelling"], set()):
            continue
        obs.append((len(descs), {"name": m["spelling"], "args": descs}))
    obs.sort(key=lambda t: t[0])
    seen, out = set(), []
    for _, o in obs:
        if o["name"] in seen:
            continue
        seen.add(o["name"]); out.append(o)
        if len(out) >= limit:
            break
    return out

def pick_tp_driver(new_members, old_idx, have_old):
    cands = []
    for m in new_members:
        if m["is_ctor"] or m["is_static"] or not m["is_public"]:
            continue
        if m["spelling"].startswith("operator"):
            continue
        descs, _ = tp_args(m["cursor"])
        if descs is None:
            continue
        rk, _ = tp_ret(m["cursor"])
        if rk is None:
            continue
        if have_old and (tuple(m["wparams"]), m["wret"]) not in old_idx.get(m["spelling"], set()):
            continue
        cands.append(((0 if not m["is_const"] else 1, len(descs)),
                      (m["spelling"], descs, rk, m["is_const"])))
    if not cands:
        return None
    cands.sort(key=lambda t: t[0])
    return cands[0][1]

def build_tp_spec_method(rec, newtree, oldtree, incdir, stubdir):
    """Build a two-process method spec from the full class API (read from the
    header, so inline observers are seen). Returns (spec, None) /
    (None, 'cannot_diff'|reason)."""
    cls_cur = rec["cursor"].semantic_parent
    if cls_cur is None or cls_cur.kind == CI.CursorKind.CLASS_TEMPLATE:
        return None, "method of class template unsupported"
    if rec.get("is_conversion"):
        return None, "conversion operator unsupported"
    classname = rec["classname"]
    hdr = cls_cur.location.file.name if cls_cur.location.file else None
    if not hdr:
        return None, "class has no header location"
    header_rel = os.path.relpath(hdr, newtree)
    if not header_rel.startswith("src/"):
        return None, "class header outside src"
    include_path = header_rel[len("src/"):]
    new_members = members_from_cursor(cls_cur)
    old_members = collect_class_api(oldtree, header_rel, classname, incdir, stubdir)
    have_old = old_members is not None
    old_idx, old_ctor_sets = _old_sig_index(old_members)

    ctor, why = discover_tp_ctor(new_members, old_ctor_sets, have_old)
    if ctor is None:
        return None, why

    if rec["is_ctor"]:
        drv = pick_tp_driver(new_members, old_idx, have_old)
        if drv is None:
            return None, "no drivable method after constructor change"
        mname, margs, mret, is_const = drv
    else:
        margs, why = tp_args(rec["cursor"])
        if margs is None:
            return None, why
        mret, why = tp_ret(rec["cursor"])
        if mret is None:
            return None, why
        if have_old and (tuple(rec["wparams"]), rec["wret"]) not in old_idx.get(rec["spelling"], set()):
            return None, "cannot_diff"
        mname, is_const = rec["spelling"], rec["is_const"]

    observers = discover_tp_observers(new_members, mname, old_idx, have_old)
    if mret == "void" and not observers:
        return None, "no observable state (void method, no observers)"
    class_cpp = re.sub(r"\.(hpp|h)$", ".cpp", "src/" + include_path)
    spec = {"kind": "method", "header": include_path, "class": classname,
            "ctor": ctor, "method": mname, "method_args": margs,
            "ret": ("void" if mret == "void" else "value"),
            "observers": observers, "seq_len": (3 if is_const else 8),
            "class_cpp": class_cpp}
    return spec, None

def build_tp_spec_function(rec, path, newtree):
    args, why = tp_args(rec["cursor"])
    if args is None:
        return None, why
    ret, why = tp_ret(rec["cursor"])
    if ret is None:
        return None, why
    # header declaring the function: its own file if a header, else sibling .hpp
    if path.endswith((".hpp", ".h", ".hh")):
        header_rel = path
        class_cpp = None
    else:
        header_rel = re.sub(r"\.(cpp|cc|cxx)$", ".hpp", path)
        class_cpp = path
    include_path = header_rel[len("src/"):] if header_rel.startswith("src/") else header_rel
    if not os.path.exists(os.path.join(newtree, header_rel)):
        return None, "no header declares this function (two-process needs one)"
    spec = {"kind": "function", "header": include_path, "name": rec["name"],
            "args": args, "ret": ("void" if ret == "void" else "value"),
            "class_cpp": class_cpp}
    return spec, None

STD_FLAG = "-std=c++20"

# ----------------------------------------------------------------- review -----
def review(repo, commit, secs, incdir, only_files):
    repo = os.path.abspath(repo)
    commit_full = git(repo, "rev-parse", commit).strip()
    subject = git(repo, "log", "-1", "--format=%s", commit).strip()
    files = changed_files(repo, commit)
    if only_files:
        keep = set(only_files)
        files = [f for f in files if f["new"] in keep or os.path.basename(f["new"]) in keep]

    workroot = os.path.join("/tmp/review_work", commit_full[:12])
    shutil.rmtree(workroot, ignore_errors=True)
    os.makedirs(workroot, exist_ok=True)

    # top-level dirs we need materialized to resolve internal #includes
    topdirs = {"src", "tests"}
    for f in files:
        topdirs.add(f["new"].split("/")[0])
        if f["old"]:
            topdirs.add(f["old"].split("/")[0])

    results = []
    fidx = 0
    with tempfile.TemporaryDirectory() as newtree, tempfile.TemporaryDirectory() as oldtree, \
         tempfile.TemporaryDirectory() as stubdir:
        materialize(repo, commit, topdirs, newtree)
        materialize(repo, f"{commit}^", topdirs, oldtree)
        for fmeta in files:
            path = fmeta["new"]
            oldpath = fmeta["old"]
            ranges = changed_line_ranges(repo, commit, path)
            new_recs = parse_functions(newtree, path, incdir, stubdir)
            if new_recs is None:
                continue
            # index old-rev definitions by name -> list of written (params, ret).
            # We compare the *written* signature (stable across revs even when a
            # typedef's header changed), not canonical tokens, to decide line-up.
            old_index = {}
            if oldpath is not None:
                old_recs = parse_functions(oldtree, oldpath, incdir, stubdir)
                if old_recs:
                    for orc in old_recs:
                        old_index.setdefault(orc["name"], []).append(
                            (tuple(orc["wparams"]), orc["wret"]))

            # group every definition in the file by class, for ctor/observer discovery
            by_class = {}
            for mr in new_recs:
                if mr["classname"]:
                    by_class.setdefault(mr["classname"], []).append(mr)

            # dedupe funcs by (name, params)
            seen = set()
            for rc in new_recs:
                if not overlaps(rc["lo"], rc["hi"], ranges):
                    continue
                key = (rc["name"], tuple(rc["params"]))
                if key in seen:
                    continue
                seen.add(key)
                rec = {"name": rc["name"], "file": path,
                       "lines": f"{rc['lo']}-{rc['hi']}",
                       "signature": f"{rc['ret_spelling']} {rc['name']}({', '.join(rc['params'])})",
                       "harness": "method" if rc["nonstatic_member"] else "function"}

                if rc["is_template"]:
                    rec.update(verdict="skipped", harness="function",
                               reason="function template (generic) unsupported")
                    results.append(rec); continue

                def apply_verdict(v, engine):
                    rec["verdict"] = v.get("verdict", "ERROR")
                    rec["engine"] = engine
                    for k in ("in", "step", "where", "old", "new", "proof", "effort",
                              "err", "stage", "counterexample_file"):
                        if k in v:
                            rec[k] = v[k]

                def tp_method():
                    nonlocal fidx
                    tp, why = build_tp_spec_method(rc, newtree, oldtree, incdir, stubdir)
                    if tp is None:
                        return None, why           # why may be "cannot_diff" or a reason
                    rec["class"] = tp["class"]; rec["method"] = tp["method"]
                    rec["ctor_args"] = tp["ctor"]; rec["seq_len"] = tp["seq_len"]
                    rec["observers"] = [o["name"] for o in tp["observers"]]
                    fidx += 1
                    work = os.path.join(workroot, f"tp{fidx:02d}")
                    return twoproc.run_two_process(repo, commit, path, oldpath, incdir, tp,
                                                   work, secs), None

                # ---- non-static method / constructor -> METHOD harness ----
                if rc["nonstatic_member"]:
                    if oldpath is None:
                        rec.update(verdict="cannot_diff",
                                   reason="file is new at this commit (no old version to diff)")
                        results.append(rec); continue
                    members = by_class.get(rc["classname"], [])
                    spec, note, skip = build_method_spec(
                        repo, commit, path, oldpath, incdir, rc, members, old_index)
                    if spec is None:
                        if note == "cannot_diff":
                            rec.update(verdict="cannot_diff", reason=skip, engine="one-tu")
                            results.append(rec); continue
                        # one-TU can't harness it (e.g. struct ctor param) -> two-process
                        v, why2 = tp_method()
                        if v is None:
                            rec.update(verdict="skipped",
                                       reason=f"{skip}; two-process: {why2}")
                        else:
                            rec["note"] = "method (two-process fallback)"
                            apply_verdict(v, "two-process")
                        results.append(rec); continue
                    rec["class"] = spec["class"]; rec["method"] = spec["method"]
                    rec["method_args"] = spec["method_args"]; rec["ret"] = spec["ret"]
                    rec["ctor_args"] = spec["ctor_args"]; rec["seq_len"] = spec["seq_len"]
                    rec["observers"] = [o["name"] for o in spec["observers"]]
                    rec["note"] = note
                    fidx += 1
                    v = run_spec(spec, workroot, fidx, rc["name"], secs)
                    apply_verdict(v, "one-tu")
                    if rec["verdict"] == "ERROR":           # one-TU build failed -> fallback
                        v2, why2 = tp_method()
                        if v2 is not None and v2.get("verdict") in ("DIFFERS", "UNDECIDED"):
                            rec["note"] = "method (two-process fallback after one-TU build error)"
                            apply_verdict(v2, "two-process")
                        elif v2 is not None and v2.get("verdict") == "ERROR":
                            apply_verdict(v2, "two-process")   # report the richer tp error
                    results.append(rec); continue

                # ---- free function / static method -> FUNCTION harness ----
                args, ret, why = sig_tokens(rc["cursor"])
                if args is None:
                    rec.update(verdict="skipped", reason=why)
                    results.append(rec); continue
                rec["args"] = args; rec["ret"] = ret

                if oldpath is None:
                    rec.update(verdict="cannot_diff",
                               reason="file is new at this commit (no old version to diff)")
                    results.append(rec); continue
                cands = old_index.get(rc["name"])
                if not cands:
                    rec.update(verdict="cannot_diff",
                               reason="function is new / removed / renamed at this commit")
                    results.append(rec); continue
                new_wsig = (tuple(rc["wparams"]), rc["wret"])
                if new_wsig not in cands:
                    rec.update(verdict="cannot_diff",
                               reason="signature changed between old and new (args/return differ)")
                    results.append(rec); continue

                fidx += 1
                fspec = {"repo": repo, "name": rc["name"], "args": args, "ret": ret,
                         "old": {"rev": f"{commit}^", "file": oldpath},
                         "new": {"rev": commit, "file": path}, "incdir": incdir}
                v = run_spec(fspec, workroot, fidx, rc["name"], secs)
                apply_verdict(v, "one-tu")
                if rec["verdict"] == "ERROR":               # one-TU build failed -> fallback
                    tp, why2 = build_tp_spec_function(rc, path, newtree)
                    if tp is not None:
                        fidx += 1
                        work = os.path.join(workroot, f"tp{fidx:02d}")
                        v2 = twoproc.run_two_process(repo, commit, path, oldpath, incdir,
                                                     tp, work, secs)
                        if v2.get("verdict") in ("DIFFERS", "UNDECIDED"):
                            rec["note"] = "function (two-process fallback after one-TU build error)"
                            apply_verdict(v2, "two-process")
                        elif v2.get("verdict") == "ERROR":
                            apply_verdict(v2, "two-process")
                results.append(rec)

    # summary
    counts = {}
    for r in results:
        counts[r["verdict"]] = counts.get(r["verdict"], 0) + 1
    need_read = [r for r in results
                 if r["verdict"] in ("DIFFERS", "UNDECIDED", "cannot_diff", "ERROR")]
    ATTEMPTED = ("DIFFERS", "PROVEN_SAME", "UNDECIDED", "ERROR")   # a spec was built+run
    VERDICT = ("DIFFERS", "PROVEN_SAME", "UNDECIDED")             # an actual verdict
    def tally(pred):
        return sum(1 for r in results if pred(r))
    harnessable = tally(lambda r: r["verdict"] in ATTEMPTED)
    methods = [r for r in results if r.get("harness") == "method"]
    report = {
        "repo": repo, "commit": commit_full, "subject": subject,
        "changed_functions": len(results),
        "harnessable": harnessable,            # spec built + engine run (incl. build ERROR)
        "verdict_produced": tally(lambda r: r["verdict"] in VERDICT),
        "build_errors": tally(lambda r: r["verdict"] == "ERROR"),
        "skipped": counts.get("skipped", 0),
        "cannot_diff": counts.get("cannot_diff", 0),
        "coverage": {
            "as_function": {
                "attempted": tally(lambda r: r.get("harness") == "function" and r["verdict"] in ATTEMPTED),
                "verdict": tally(lambda r: r.get("harness") == "function" and r["verdict"] in VERDICT),
            },
            "as_method": {
                "changed_methods": tally(lambda r: r.get("harness") == "method"),
                "attempted": tally(lambda r: r.get("harness") == "method" and r["verdict"] in ATTEMPTED),
                "verdict": tally(lambda r: r.get("harness") == "method" and r["verdict"] in VERDICT),
                "build_errors": tally(lambda r: r.get("harness") == "method" and r["verdict"] == "ERROR"),
            },
            "by_engine": {
                "one_tu_verdict": tally(lambda r: r.get("engine") == "one-tu" and r["verdict"] in VERDICT),
                "two_process_verdict": tally(lambda r: r.get("engine") == "two-process" and r["verdict"] in VERDICT),
                "two_process_rows": tally(lambda r: r.get("engine") == "two-process"),
                "two_process_differs": tally(lambda r: r.get("engine") == "two-process" and r["verdict"] == "DIFFERS"),
                "two_process_error": tally(lambda r: r.get("engine") == "two-process" and r["verdict"] == "ERROR"),
            },
        },
        "verdict_counts": counts,
        "need_human_read": [r["name"] for r in need_read],
        "functions": results,
    }
    return report

# ------------------------------------------------------------------ html ------
def esc(s):
    return html.escape(str(s))

def render_html(rep):
    rows = []
    order = {"DIFFERS": 0, "ERROR": 1, "cannot_diff": 2, "UNDECIDED": 3,
             "skipped": 4, "PROVEN_SAME": 5}
    for r in sorted(rep["functions"], key=lambda x: order.get(x["verdict"], 9)):
        v = r["verdict"]
        cls = {"DIFFERS": "differs", "PROVEN_SAME": "same", "UNDECIDED": "undecided",
               "cannot_diff": "cannot", "skipped": "skipped", "ERROR": "error"}.get(v, "")
        detail = ""
        if v == "DIFFERS":
            where = ""
            if r.get("where") == "constructor":
                where = "<span class=lbl>at constructor</span><br>"
            elif "step" in r:
                where = f"<span class=lbl>at step {esc(r.get('step'))}</span><br>"
            detail = (f"<div class=cx>{where}<span class=lbl>in</span> <code>{esc(r.get('in',''))}</code><br>"
                      f"<span class=lbl>old</span> <code class=old>{esc(r.get('old',''))}</code>"
                      f" &nbsp;&ne;&nbsp; <span class=lbl>new</span> <code class=new>{esc(r.get('new',''))}</code>"
                      f"<div class=proof>found by: {esc(r.get('proof',''))}</div></div>")
        elif v == "UNDECIDED":
            eff = r.get("effort", {})
            detail = f"<div class=eff>no diff found &mdash; effort: {esc(json.dumps(eff))}</div>"
        elif v == "PROVEN_SAME":
            detail = f"<div class=proof>{esc(r.get('proof',''))}</div>"
        elif v in ("cannot_diff", "skipped"):
            detail = f"<div class=reason>{esc(r.get('reason',''))}</div>"
        elif v == "ERROR":
            detail = f"<div class=reason>{esc(r.get('stage',''))}: {esc(r.get('err',''))}</div>"
        hkind = r.get("harness", "function")
        eng = r.get("engine")
        engtag = f" <span class=eng>{esc(eng)}</span>" if eng else ""
        htag = ""
        if hkind == "method":
            seq = r.get("seq_len")
            obs = ", ".join(r.get("observers", []))
            def _carg(a):   # one-TU stores token strings; two-process stores descriptors
                if isinstance(a, dict):
                    return a.get("name", a.get("t", "?")) if a.get("t") == "struct" else a.get("t", "?")
                return str(a)
            cargs = ", ".join(_carg(a) for a in r.get("ctor_args", []))
            htag = (f"<div class=hk>method harness &middot; ctor({esc(cargs)})"
                    f" &middot; seq_len={esc(seq)}"
                    + (f" &middot; observers: {esc(obs)}" if obs else "") + "</div>")
        rows.append(f"""<tr class="row {cls}">
  <td class=verdict><span class="badge {cls}">{esc(v)}</span>
      <div class=hkind>{esc(hkind)}{engtag}</div></td>
  <td class=fn><code>{esc(r['name'])}</code><div class=sig>{esc(r.get('signature',''))}</div>
      <div class=loc>{esc(r['file'])}:{esc(r['lines'])}</div>{htag}</td>
  <td class=detail>{detail}</td>
</tr>""")
    c = rep["verdict_counts"]
    chips = " ".join(
        f"<span class='chip {k}'>{esc(k)}: {esc(v)}</span>"
        for k, v in sorted(c.items()))
    return f"""<!DOCTYPE html><html><head><meta charset=utf-8>
<title>diffcheck review {esc(rep['commit'][:12])}</title>
<style>
 body{{font:14px/1.5 -apple-system,Segoe UI,Roboto,sans-serif;margin:0;background:#f6f7f9;color:#1b1f23}}
 header{{background:#1b1f23;color:#fff;padding:18px 28px}}
 header h1{{margin:0;font-size:18px}} header .sub{{opacity:.75;font-size:13px;margin-top:4px}}
 .bar{{padding:14px 28px;background:#fff;border-bottom:1px solid #e1e4e8}}
 .chip{{display:inline-block;padding:3px 10px;border-radius:12px;margin-right:6px;font-size:12px;font-weight:600;background:#eaecef}}
 .chip.DIFFERS{{background:#ffd7d5;color:#86181d}} .chip.PROVEN_SAME{{background:#d7f5dd;color:#1a7f37}}
 .chip.UNDECIDED{{background:#fff1c2;color:#7a5b00}} .chip.cannot_diff{{background:#ffe3c2;color:#8a4b00}}
 .chip.skipped{{background:#e1e4e8;color:#57606a}} .chip.ERROR{{background:#ffd7d5;color:#86181d}}
 .read{{padding:8px 28px;background:#fff;border-bottom:1px solid #e1e4e8;font-size:13px}}
 table{{border-collapse:collapse;width:100%;background:#fff}}
 td{{padding:12px 16px;border-bottom:1px solid #eef0f2;vertical-align:top}}
 td.verdict{{width:120px}} td.fn{{width:38%}}
 .badge{{display:inline-block;padding:3px 8px;border-radius:5px;font-size:11px;font-weight:700;letter-spacing:.02em}}
 .badge.differs{{background:#cf222e;color:#fff}} .badge.same{{background:#2da44e;color:#fff}}
 .badge.undecided{{background:#d4a72c;color:#1b1f23}} .badge.cannot{{background:#bc4c00;color:#fff}}
 .badge.skipped{{background:#8c959f;color:#fff}} .badge.error{{background:#cf222e;color:#fff}}
 code{{font:12px/1.4 ui-monospace,SFMono-Regular,Menlo,monospace;background:#f3f4f6;padding:1px 4px;border-radius:4px;word-break:break-all}}
 .sig{{color:#57606a;font-size:12px;margin-top:4px}} .loc{{color:#8c959f;font-size:11px;margin-top:2px}}
 .cx code.old{{background:#ffebe9}} .cx code.new{{background:#dafbe1}}
 .lbl{{color:#57606a;font-size:11px;font-weight:600;text-transform:uppercase}}
 .proof{{color:#57606a;font-size:11px;margin-top:6px;font-style:italic}}
 .reason,.eff{{color:#57606a;font-size:12px}}
 tr.same{{opacity:.5}} tr.same:hover{{opacity:1}}
 .hkind{{color:#8c959f;font-size:10px;text-transform:uppercase;margin-top:4px;letter-spacing:.03em}}
 .hk{{color:#6639ba;font-size:11px;margin-top:5px;background:#f3eefc;display:inline-block;padding:2px 7px;border-radius:4px}}
 .eng{{display:inline-block;background:#0969da;color:#fff;font-size:9px;padding:1px 5px;border-radius:3px;margin-left:4px;vertical-align:middle}}
</style></head><body>
<header><h1>diffcheck &mdash; differential review</h1>
<div class=sub>{esc(rep['commit'])} &nbsp;&middot;&nbsp; {esc(rep['subject'])}</div></header>
<div class=bar>{chips}
  &nbsp; <b>{esc(rep['changed_functions'])}</b> changed functions,
  <b>{esc(rep['harnessable'])}</b> harnessable (spec built+run),
  <b>{esc(rep['verdict_produced'])}</b> gave a verdict,
  <b>{esc(rep['build_errors'])}</b> build-ERROR,
  <b>{esc(rep['skipped'])}</b> skipped.
  <div style="margin-top:6px;font-size:12px;color:#57606a">as function: {esc(rep['coverage']['as_function']['attempted'])} run / {esc(rep['coverage']['as_function']['verdict'])} verdict
  &nbsp;&middot;&nbsp; as method: {esc(rep['coverage']['as_method']['changed_methods'])} changed-methods, {esc(rep['coverage']['as_method']['attempted'])} run / {esc(rep['coverage']['as_method']['verdict'])} verdict / {esc(rep['coverage']['as_method']['build_errors'])} build-ERROR</div></div>
<div class=read><b>{len(rep['need_human_read'])}</b> function(s) a human still needs to read
  (DIFFERS + UNDECIDED + cannot_diff + ERROR). PROVEN_SAME rows are greyed/folded.</div>
<table>{''.join(rows)}</table>
</body></html>"""

# ------------------------------------------------------------------ main ------
def main():
    av = sys.argv[1:]
    if len(av) < 2:
        print(__doc__); sys.exit(2)
    repo, commit = av[0], av[1]
    secs = int(av[av.index("--secs") + 1]) if "--secs" in av else 15
    out = av[av.index("--out") + 1] if "--out" in av else None
    htmlout = av[av.index("--html") + 1] if "--html" in av else None
    incdir = av[av.index("--incdir") + 1] if "--incdir" in av else "src"
    libc = av[av.index("--libclang") + 1] if "--libclang" in av else None
    only = []
    i = 0
    while i < len(av):
        if av[i] == "--only-file":
            only.append(av[i + 1]); i += 2
        else:
            i += 1

    lib = _find_libclang(libc)
    if lib:
        CI.Config.set_library_file(lib)
    else:
        sys.stderr.write("warning: libclang.so not found; parsing may fail\n")

    rep = review(repo, commit, secs, incdir, only)

    if out:
        with open(out, "w") as f:
            json.dump(rep, f, indent=2)
        print(f"wrote {out}")
    else:
        print(json.dumps(rep, indent=2))
    if htmlout:
        with open(htmlout, "w") as f:
            f.write(render_html(rep))
        print(f"wrote {htmlout}")

if __name__ == "__main__":
    main()
