#!/usr/bin/env python3
"""prove.py SPEC.json  -> prints a single final-line JSON verdict.

SOUND prover for the "PROVEN_SAME" verdict of diffcheck. A wrong PROVEN_SAME is a
catastrophic failure, so every proof here is sound by construction and, when in
doubt, we return {"verdict":"unsupported"} rather than risk a false proof.

Two proof methods, tried in order:

  1. identical normalized assembly  (primary)
       Compile OLD and NEW each in their own translation unit with the SAME
       compiler + flags, at -O2 (and also -O0, -Os). Build, for each side, the
       canonical form of the TARGET function together with the transitive
       closure of every TU-internal symbol it references (helper functions AND
       data objects such as lookup tables / string literals). Internal symbols
       are renamed by a deterministic DFS from the target so names don't matter;
       external symbols (memcpy, operator new, ...) are kept by name so a change
       of callee is a real difference; local labels are renamed by first
       appearance. If the two canonical forms are byte-identical at ANY one
       optimisation level -> PROVEN_SAME. Identical machine code (+ identical
       referenced data) => identical behaviour.

  2. z3  (secondary, narrow, bonus)
       Only for pure straight-line `return <expr>;` functions over UNSIGNED
       integer parameters (u32/u64) with an unsigned/bool return, where C++
       arithmetic is well-defined wraparound (no signed-overflow UB to reason
       about). Build bit-vector formulas for OLD and NEW and ask z3 for an input
       where they differ. UNSAT over the full domain -> PROVEN_SAME; SAT ->
       DIFFERS with the model. Anything outside this tiny grammar -> unsupported.

  3. otherwise  {"verdict":"unsupported", "tried":[...]}
"""

import sys, os, json, subprocess, re, tempfile, hashlib

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = "/tmp/prove_work"
os.makedirs(WORK, exist_ok=True)


def prep(repo, rev, path):
    out = subprocess.check_output([sys.executable, os.path.join(HERE, "prep.py"), repo, rev, path])
    return json.loads(out)


# ---------------------------------------------------------------------------
# Method 1: identical normalized assembly
# ---------------------------------------------------------------------------

DROP_DIRECTIVES = (
    ".cfi", ".loc", ".file", ".ident", ".size", ".type", ".align", ".p2align",
    ".globl", ".local", ".weak", ".section", ".text", ".data", ".bss",
    ".hidden", ".protected", ".internal", ".comm", ".set", ".subsection",
    ".pushsection", ".popsection", ".previous",
)

# data-emitting directives we KEEP (they are the bytes of a data object)
KEEP_DATA = (
    ".byte", ".value", ".short", ".word", ".long", ".int", ".quad", ".octa",
    ".string", ".ascii", ".asciz", ".zero", ".skip", ".space", ".float",
    ".double", ".single", ".dc", ".sleb128", ".uleb128",
)

LABEL_RE = re.compile(r"^(\.?[A-Za-z_][A-Za-z0-9_.$]*):\s*$")
SYM_RE = re.compile(r"[A-Za-z_.$][A-Za-z0-9_.$]*")


def strip_comment(line):
    """Remove a trailing '#' assembler comment, respecting quotes."""
    out = []
    q = False
    i = 0
    while i < len(line):
        c = line[i]
        if c == '"' and (i == 0 or line[i - 1] != "\\"):
            q = not q
            out.append(c)
        elif c == "#" and not q:
            break
        else:
            out.append(c)
        i += 1
    return "".join(out)


def compile_asm(tu_text, repo, incdir, level):
    """Compile a TU to assembly; return the asm text, or None on failure."""
    h = hashlib.sha1(tu_text.encode()).hexdigest()[:12]
    src = os.path.join(WORK, f"tu_{h}_{level}.cpp")
    asm = os.path.join(WORK, f"tu_{h}_{level}.s")
    with open(src, "w") as f:
        f.write(tu_text)
    cmd = ["g++", f"-{level}", "-std=c++20", f"-I{repo}/{incdir}", "-S",
           "-fno-asynchronous-unwind-tables", "-fcf-protection=none",
           src, "-o", asm]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(asm):
        return None
    return open(asm).read()


def make_tu(prep_json, name, extra_includes):
    incs = []
    for inc in prep_json["includes"] + list(extra_includes):
        if inc not in incs:
            incs.append(inc)
    inc_text = "\n".join(incs)
    body = prep_json["body"]
    # Force out-of-line emission of the target by taking its address.
    return (f"{inc_text}\n{body}\n"
            f"void* dc_force_emit_target = (void*)(&{name});\n")


def parse_items(asm):
    """Return (typed, items, aliases):
       typed[name]   = 'function' | 'object'
       items[name]   = list of raw lines that make up that symbol's body
                       (from its 'name:' label up to the next typed-symbol label).
       aliases[name] = target symbol it is defined equal to (via '.set A,B' or
                       'A = B'). Critical for soundness: GCC emits the complete-
                       object constructor C1 as a weak alias to the base-object
                       constructor C2 (which holds the member initialisers), so a
                       ctor difference is only visible if the alias is followed.
    """
    typed = {}
    aliases = {}
    for line in asm.splitlines():
        s = line.strip()
        m = re.match(r"\.type\s+([^,]+),\s*@(function|object)", s)
        if m:
            typed[m.group(1).strip()] = m.group(2)
            continue
        m = re.match(r"\.set\s+([^,]+),\s*(.+)$", s)
        if m:
            aliases[m.group(1).strip()] = m.group(2).strip()
            continue
        m = re.match(r"([A-Za-z_.$][\w.$]*)\s*=\s*([A-Za-z_.$][\w.$]*)\s*$", s)
        if m:
            aliases[m.group(1).strip()] = m.group(2).strip()
    items = {}
    cur = None
    for line in asm.splitlines():
        s = line.strip()
        m = LABEL_RE.match(s)
        if m and m.group(1) in typed:
            cur = m.group(1)
            items[cur] = []
            continue
        if cur is not None:
            items[cur].append(line)
    return typed, items, aliases


def demangle_all(names):
    if not names:
        return {}
    p = subprocess.run(["c++filt"], input="\n".join(names), capture_output=True, text=True)
    out = p.stdout.splitlines()
    return {n: (out[i] if i < len(out) else n) for i, n in enumerate(names)}


def find_target(typed, name):
    """Find the single internal function symbol whose demangled name is the
    target. Return its mangled symbol, or None if zero / ambiguous."""
    funcs = [s for s, k in typed.items() if k == "function"]
    dm = demangle_all(funcs)
    matches = []
    for sym, d in dm.items():
        d = d.strip()
        # function name part is everything before the first '(' at top level
        base = d.split("(")[0]
        if base == name:
            matches.append(sym)
    if len(matches) == 1:
        return matches[0]
    return None  # 0 or >1 -> ambiguous, be conservative


def canonicalize(asm, name):
    """Build the canonical normalized form of the target function plus the
    transitive closure of every TU-internal symbol it references.
    Return the canonical string, or None if we cannot reliably isolate it."""
    typed, items, aliases = parse_items(asm)
    target = find_target(typed, name)
    if target is None or target not in items:
        return None

    internal = set(items.keys())  # every symbol actually DEFINED in this TU

    def resolve(sym):
        """Follow '.set'/'=' aliases to the symbol that actually holds the body."""
        seen = set()
        while sym in aliases and sym not in seen:
            seen.add(sym)
            sym = aliases[sym]
        return sym

    # Phase 1: reduce each item to the behaviourally-meaningful (KEPT) lines
    # only -- instructions + data-emitting directives + referenced labels --
    # dropping metadata directives and comments. We keep raw internal symbol
    # names here; they get canonicalised in phase 3. This is also what the DFS
    # walks, so scaffolding referenced only from dropped directives (e.g. the
    # address-taking helper object) never enters the comparison.
    def kept_lines(sym):
        out = []
        for raw in items.get(sym, []):
            line = strip_comment(raw).strip()
            if not line:
                continue
            m = LABEL_RE.match(line)
            if m:
                out.append(("label", m.group(1)))
                continue
            if line.startswith("."):
                head = line.split()[0]
                if any(line.startswith(d) for d in DROP_DIRECTIVES):
                    continue
                if not any(head == d for d in KEEP_DATA):
                    continue  # unknown metadata directive -> drop (safe)
            out.append(("code", line))
        return out

    kept = {s: kept_lines(s) for s in internal}

    # Phase 2: DFS from the target over references that appear in KEPT lines,
    # assigning canonical indices in first-appearance (textual) order.
    index = {}
    order = []

    def visit(sym):
        if sym in index:
            return
        index[sym] = len(index)
        order.append(sym)
        for kind, text in kept.get(sym, []):
            for tok in SYM_RE.findall(text):
                r = resolve(tok)
                if r in internal and r not in index:
                    visit(r)

    visit(target)

    # Phase 3: emit canonical text. Local labels renamed globally by first
    # appearance; internal symbols -> @index; external symbols kept by name.
    local_map = {}

    def local_name(lbl):
        if lbl not in local_map:
            local_map[lbl] = f".LBL{len(local_map)}"
        return local_map[lbl]

    def sub_syms(text):
        def repl(mo):
            tok = mo.group(0)
            r = resolve(tok)
            if r in internal:
                # only reachable internal symbols were indexed; an internal ref
                # (possibly via alias) from a *kept* line is always visited
                return f"@{index[r]}"
            if tok.startswith(".L"):
                return local_name(tok)
            return tok
        return re.sub(r"\s+", " ", SYM_RE.sub(repl, text)).strip()

    chunks = []
    for i, sym in enumerate(order):
        kind = typed[sym]
        body = []
        for lk, text in kept[sym]:
            if lk == "label":
                if text in internal:
                    continue  # the symbol's own defining label(s): drop
                if text.startswith("."):
                    body.append(local_name(text) + ":")
                else:
                    body.append(text + ":")
            else:
                body.append(sub_syms(text))
        chunks.append(f"#{kind}@{i}#\n" + "\n".join(body))
    return "\n".join(chunks)


def asm_eq(spec):
    repo = spec["repo"]
    incdir = spec.get("incdir", "src")
    name = spec["name"]
    extra = spec.get("includes_extra", [])
    o = prep(repo, spec["old"]["rev"], spec["old"]["file"])
    n = prep(repo, spec["new"]["rev"], spec["new"]["file"])
    tu_old = make_tu(o, name, extra)
    tu_new = make_tu(n, name, extra)
    tried = []
    for level in ("O2", "O0", "Os"):
        a_old = compile_asm(tu_old, repo, incdir, level)
        a_new = compile_asm(tu_new, repo, incdir, level)
        if a_old is None or a_new is None:
            tried.append(f"asm:{level}:compile-failed")
            continue
        c_old = canonicalize(a_old, name)
        c_new = canonicalize(a_new, name)
        if c_old is None or c_new is None:
            tried.append(f"asm:{level}:isolate-failed")
            continue
        if c_old == c_new:
            return {"verdict": "PROVEN_SAME", "proof": f"identical -{level} asm"}, tried
        tried.append(f"asm:{level}:differ")
    return None, tried


# ---------------------------------------------------------------------------
# Method 2: z3 (narrow, sound, bonus) -- pure straight-line unsigned-int funcs
# ---------------------------------------------------------------------------

# u32 only: C++ `unsigned` arithmetic is exact 32-bit wraparound with NO undefined
# behaviour for + - * & | ^ ~ and unary -, so BitVec32 models it faithfully.
# (u64 excluded to avoid width-mixing with int literals; / % and variable shifts
#  excluded in the parser because they can hit C++ UB -> never sound to prove.)
Z3_TYPES = {"u32": 32}


def extract_fn_source(body, name):
    """Find the (single) definition of `name` in the body and return
    (params, return_expr) if it is exactly  <ret> name(<params>) { return E; }
    with nothing else. Otherwise None. Very strict on purpose."""
    short = name.split("::")[-1]
    # locate "short(" definitions and try to bracket-match a single return body
    for m in re.finditer(re.escape(short) + r"\s*\(", body):
        # back up is not needed; capture params then body
        i = m.end() - 1  # at '('
        depth = 0
        j = i
        while j < len(body):
            if body[j] == "(":
                depth += 1
            elif body[j] == ")":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        if j >= len(body):
            continue
        params = body[i + 1:j]
        k = j + 1
        while k < len(body) and body[k] in " \t\r\n":
            k += 1
        if k >= len(body) or body[k] != "{":
            continue
        depth = 0
        e = k
        while e < len(body):
            if body[e] == "{":
                depth += 1
            elif body[e] == "}":
                depth -= 1
                if depth == 0:
                    break
            e += 1
        inner = body[k + 1:e].strip()
        bm = re.fullmatch(r"return\s+(.+?);", inner, re.S)
        if not bm:
            return None
        return params.strip(), bm.group(1).strip()
    return None


def parse_params(params):
    """Return [(name,token)] for a strict unsigned-only signature, else None."""
    if params.strip() == "":
        return []
    out = []
    for part in params.split(","):
        part = part.strip()
        # accept forms like "U32 a", "uint32_t a", "unsigned int a", "unsigned a"
        mm = re.fullmatch(r"([A-Za-z_][\w: ]*?)\s+([A-Za-z_]\w*)", part)
        if not mm:
            return None
        ty = re.sub(r"\s+", " ", mm.group(1).strip())
        var = mm.group(2)
        # u32 only -- see Z3_TYPES note.
        tok = {
            "U32": "u32", "uint32_t": "u32", "unsigned int": "u32",
            "unsigned": "u32",
        }.get(ty)
        if tok is None or tok not in Z3_TYPES:
            return None
        out.append((var, tok))
    return out


def z3_prove(spec):
    try:
        import z3
    except Exception:
        return None, ["z3:not-available"]
    # args/ret must be unsigned ints only
    if spec["ret"] not in ("uint", "bool"):
        return None, ["z3:ret-unsupported"]
    for t in spec["args"]:
        if t not in Z3_TYPES:
            return None, ["z3:arg-unsupported"]
    repo = spec["repo"]
    name = spec["name"]
    o = prep(repo, spec["old"]["rev"], spec["old"]["file"])
    n = prep(repo, spec["new"]["rev"], spec["new"]["file"])
    eo = extract_fn_source(o["body"], name)
    en = extract_fn_source(n["body"], name)
    if eo is None or en is None:
        return None, ["z3:not-straightline"]
    po, expro = eo
    pn, exprn = en
    pp_o = parse_params(po)
    pp_n = parse_params(pn)
    if pp_o is None or pp_n is None or [t for _, t in pp_o] != [t for _, t in pp_n]:
        return None, ["z3:params-unsupported"]
    # shared z3 symbols by positional arg
    width = [Z3_TYPES[t] for _, t in pp_o]
    zvars = [z3.BitVec(f"arg{i}", w) for i, w in enumerate(width)]

    class Bail(Exception):
        pass

    def build(expr, pnames):
        env = {pnames[i]: zvars[i] for i in range(len(pnames))}
        toks = tokenize_expr(expr)
        parser = ExprParser(toks, env, z3)
        val = parser.parse()
        if not parser.at_end():
            raise Bail("trailing tokens")
        return val

    try:
        vo = build(expro, [v for v, _ in pp_o])
        vn = build(exprn, [v for v, _ in pp_n])
    except Bail:
        return None, ["z3:expr-unsupported"]
    except Exception:
        return None, ["z3:expr-error"]

    # normalize both to a common comparison width (zero-extend bitvecs)
    s = z3.Solver()
    # values may be BoolRef (from comparisons) or BitVec; coerce consistently
    def as_bv(x):
        if z3.is_bool(x):
            return z3.If(x, z3.BitVecVal(1, 64), z3.BitVecVal(0, 64))
        if x.size() < 64:
            return z3.ZeroExt(64 - x.size(), x)
        return x
    s.add(as_bv(vo) != as_bv(vn))
    r = s.check()
    if r == z3.unsat:
        return {"verdict": "PROVEN_SAME", "proof": "z3 (UNSAT over full unsigned domain)"}, ["z3:unsat"]
    if r == z3.sat:
        m = s.model()
        inparts = []
        decoded = {}
        for i, (vn_, _) in enumerate(pp_o):
            val = m.eval(zvars[i], model_completion=True)
            iv = val.as_long()
            inparts.append(f"a{i}={iv}")
            decoded[f"a{i}"] = iv
        return {"verdict": "DIFFERS", "proof": "z3",
                "in": ", ".join(inparts)}, ["z3:sat"]
    return None, ["z3:unknown"]


# tiny, strict arithmetic expression parser -> z3 bitvector (unsigned)
def tokenize_expr(s):
    toks = []
    i = 0
    two = {"<<", ">>", "<=", ">=", "==", "!=", "&&", "||"}
    while i < len(s):
        c = s[i]
        if c in " \t\r\n":
            i += 1
            continue
        if s[i:i + 2] in two:
            toks.append(s[i:i + 2])
            i += 2
            continue
        if c in "+-*/%()&|^~<>":
            toks.append(c)
            i += 1
            continue
        if c.isdigit():
            j = i
            while j < len(s) and (s[j].isalnum() or s[j] in "xX"):
                j += 1
            toks.append(s[i:j])
            i = j
            continue
        if c.isalpha() or c == "_":
            j = i
            while j < len(s) and (s[j].isalnum() or s[j] == "_"):
                j += 1
            toks.append(s[i:j])
            i = j
            continue
        raise ValueError(f"bad char {c!r}")
    return toks


class ExprParser:
    """Recursive-descent for a strict unsigned-int subset. Any construct outside
    the grammar raises, forcing z3 path to bail (-> unsupported, never a proof)."""

    def __init__(self, toks, env, z3):
        self.t = toks
        self.i = 0
        self.env = env
        self.z3 = z3

    def at_end(self):
        return self.i >= len(self.t)

    def peek(self):
        return self.t[self.i] if self.i < len(self.t) else None

    def eat(self, tok=None):
        c = self.t[self.i]
        if tok is not None and c != tok:
            raise ValueError("expected " + tok)
        self.i += 1
        return c

    def parse(self):
        return self.p_or()

    def _bool(self, x):
        z3 = self.z3
        if z3.is_bool(x):
            return x
        return x != z3.BitVecVal(0, x.size())

    def _bv(self, x):
        z3 = self.z3
        if z3.is_bool(x):
            return z3.If(x, z3.BitVecVal(1, 32), z3.BitVecVal(0, 32))
        return x

    def p_or(self):
        x = self.p_and()
        while self.peek() == "||":
            self.eat()
            y = self.p_and()
            x = self.z3.Or(self._bool(x), self._bool(y))
        return x

    def p_and(self):
        x = self.p_bitor()
        while self.peek() == "&&":
            self.eat()
            y = self.p_bitor()
            x = self.z3.And(self._bool(x), self._bool(y))
        return x

    def p_bitor(self):
        x = self.p_bitxor()
        while self.peek() == "|":
            self.eat()
            x = self._bv(x) | self._bv(self.p_bitxor())
        return x

    def p_bitxor(self):
        x = self.p_bitand()
        while self.peek() == "^":
            self.eat()
            x = self._bv(x) ^ self._bv(self.p_bitand())
        return x

    def p_bitand(self):
        x = self.p_eq()
        while self.peek() == "&":
            self.eat()
            x = self._bv(x) & self._bv(self.p_eq())
        return x

    def p_eq(self):
        x = self.p_rel()
        while self.peek() in ("==", "!="):
            op = self.eat()
            y = self.p_rel()
            a, b = self._bv(x), self._bv(y)
            x = (a == b) if op == "==" else (a != b)
        return x

    def p_rel(self):
        x = self.p_shift()
        while self.peek() in ("<", ">", "<=", ">="):
            op = self.eat()
            a, b = self._bv(x), self._bv(self.p_shift())
            z3 = self.z3
            x = {"<": z3.ULT, ">": z3.UGT, "<=": z3.ULE, ">=": z3.UGE}[op](a, b)
        return x

    def p_shift(self):
        z3 = self.z3
        x = self.p_add()
        while self.peek() in ("<<", ">>"):
            op = self.eat()
            a = self._bv(x)
            b = self._bv(self.p_add())
            # C++ UB if the shift amount >= bit width, so ONLY accept a constant
            # literal strictly less than the width; anything else -> bail (sound).
            if not z3.is_bv_value(b):
                raise ValueError("non-constant shift amount")
            amt = b.as_long()
            if amt < 0 or amt >= a.size():
                raise ValueError("shift amount out of range (UB)")
            sh = z3.BitVecVal(amt, a.size())
            x = (a << sh) if op == "<<" else z3.LShR(a, sh)  # unsigned (logical) shr
        return x

    def p_add(self):
        x = self.p_mul()
        while self.peek() in ("+", "-"):
            op = self.eat()
            a, b = self._bv(x), self._bv(self.p_mul())
            x = (a + b) if op == "+" else (a - b)
        return x

    def p_mul(self):
        x = self.p_unary()
        while self.peek() in ("*", "/", "%"):
            op = self.eat()
            a, b = self._bv(x), self._bv(self.p_unary())
            if op == "*":
                x = a * b
            else:
                # '/' and '%' can divide by zero (C++ UB) -> never sound to model
                # as z3's total UDiv/URem. Bail out to 'unsupported'.
                raise ValueError("division/modulo not modelled (possible UB)")
        return x

    def p_unary(self):
        c = self.peek()
        if c == "-":
            self.eat()
            return -self._bv(self.p_unary())
        if c == "+":
            self.eat()
            return self.p_unary()
        if c == "~":
            self.eat()
            return ~self._bv(self.p_unary())
        if c == "!":
            self.eat()
            return self.z3.Not(self._bool(self.p_unary()))
        return self.p_atom()

    def p_atom(self):
        c = self.eat()
        if c == "(":
            x = self.p_or()
            self.eat(")")
            return x
        if c in self.env:
            return self.env[c]
        # integer literal (allow 0x..., trailing u/U/l/L)
        lit = c.rstrip("uUlL")
        try:
            val = int(lit, 0)
        except ValueError:
            raise ValueError("unknown atom " + c)
        return self.z3.BitVecVal(val, 32)


# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# Method path: "kind":"method" specs  (stateful objects)
# ---------------------------------------------------------------------------
# The method harness (synth.build_method) constructs Old::C and New::C with the
# SAME ctor args, then over a fuzzed call sequence drives `method` and reads
# every `observer`, comparing the method return + all observer returns after
# each step. So the WHOLE surface the harness can observe is exactly:
#       ctor(ctor_args)  +  method(method_args)  +  each observer(args)
# operating on an object of layout C. We return PROVEN_SAME only if ALL of:
#   (1) C's data layout (field offsets/types/size/align) is identical old vs new
#       -- compiler-authoritative, via clang's record-layout dump;
#   (2) the driven method compiles to identical canonical asm;
#   (3) EVERY observer compiles to identical canonical asm;
#   (4) the constructor used compiles to identical canonical asm;
# with (2)-(4) all identical at ONE common optimisation level. Then identical
# code (+ referenced data, via the DFS closure) runs on an identical-layout
# object from an identical initial state (ctor) under identical inputs, so every
# method/observer return is identical at every step of every sequence => the
# harness can observe no difference. If ANY of (1)-(4) can't be isolated or
# differs -> unsupported (never a guess). Each function is force-emitted and
# isolated through a dedicated noinline wrapper so the existing call-graph
# canonicaliser (which follows non-inlined callees + data) applies unchanged.

TOKEN_CTYPE = {
    "str": ["std::string_view"], "cstr": ["const char*"],
    "cstrlen": ["const char*", "size_t"],
    "i8": ["int8_t"], "u8": ["uint8_t"], "i16": ["int16_t"], "u16": ["uint16_t"],
    "i32": ["int32_t"], "u32": ["uint32_t"], "i64": ["int64_t"], "u64": ["uint64_t"],
    "bool": ["bool"], "f32": ["float"], "f64": ["double"],
}


def build_param_list(tokens, prefix):
    """(param-decl string, call-arg string) for a decoder-token list. cstrlen
    expands to two params (pointer + length), matching ARGMAP/the harness."""
    decls, args, idx = [], [], 0
    for tok in tokens:
        for ctype in TOKEN_CTYPE[tok]:
            pn = f"{prefix}{idx}"
            decls.append(f"{ctype} {pn}")
            args.append(pn)
            idx += 1
    return ", ".join(decls), ", ".join(args)


def method_wrapper_names(spec):
    return ["dc_make", "dc_method"] + [f"dc_obs{i}" for i in range(len(spec.get("observers", [])))]


def make_method_tu(prep_json, spec):
    incs = []
    for inc in prep_json["includes"] + list(spec.get("includes_extra", [])):
        if inc not in incs:
            incs.append(inc)
    inc_text = "\n".join(incs)
    cls = spec["class"]
    wr = []
    cdecl, cargs = build_param_list(spec.get("ctor_args", []), "c")
    s = ", " if cdecl else ""
    wr.append(f"__attribute__((used,noinline)) static void dc_make(void* dcp{s}{cdecl})"
              f" {{ ::new(dcp) {cls}({cargs}); }}")
    mdecl, margs = build_param_list(spec.get("method_args", []), "m")
    s = ", " if mdecl else ""
    wr.append(f"__attribute__((used,noinline)) static decltype(auto) dc_method({cls}* dco{s}{mdecl})"
              f" {{ return dco->{spec['method']}({margs}); }}")
    for i, ob in enumerate(spec.get("observers", [])):
        odecl, oargs = build_param_list(ob.get("args", []), f"o{i}_")
        s = ", " if odecl else ""
        wr.append(f"__attribute__((used,noinline)) static decltype(auto) dc_obs{i}({cls}* dco{s}{odecl})"
                  f" {{ return dco->{ob['name']}({oargs}); }}")
    preamble = ("#include <cstdint>\n#include <cstddef>\n#include <new>\n"
                "#include <string>\n#include <string_view>\n")
    return f"{inc_text}\n{preamble}{prep_json['body']}\n" + "\n".join(wr) + "\n"


def class_layout(prep_json, spec, repo, incdir):
    """Return the normalized clang record-layout block for spec['class'], or None.
    Compiler-authoritative field offsets/types/size/align under the platform ABI."""
    incs = []
    for inc in prep_json["includes"] + list(spec.get("includes_extra", [])):
        if inc not in incs:
            incs.append(inc)
    cls = spec["class"]
    tu = ("\n".join(incs) + "\n" + prep_json["body"] +
          f"\nenum {{ dc_force_layout = sizeof({cls}) }};\n")
    h = hashlib.sha1(tu.encode()).hexdigest()[:12]
    src = os.path.join(WORK, f"lay_{h}.cpp")
    with open(src, "w") as f:
        f.write(tu)
    r = subprocess.run(
        ["clang++", "-std=c++20", f"-I{repo}/{incdir}",
         "-Xclang", "-fdump-record-layouts", "-emit-llvm", "-c", src, "-o", "/dev/null"],
        capture_output=True, text=True)
    lines = r.stdout.splitlines()
    hdr = re.compile(r"\|\s*(?:struct|class|union)\s+" + re.escape(cls) +
                     r"(?:\s*\(empty\))?\s*$")
    block, i = None, 0
    while i < len(lines):
        if hdr.search(lines[i]):
            block = [lines[i]]
            i += 1
            while i < len(lines):
                block.append(lines[i])
                if lines[i].rstrip().endswith("]"):  # end of the [sizeof.. nvalign..] summary
                    break
                i += 1
            break
        i += 1
    if block is None:
        return None
    norm = []
    for ln in block:
        ln = re.sub(r"\s+", " ", ln).strip()
        ln = ln.replace(cls, "C")  # neutralise the record's own name
        norm.append(ln)
    return "\n".join(norm)


def method_asm_eq(spec):
    repo = spec["repo"]
    incdir = spec.get("incdir", "src")
    o = prep(repo, spec["old"]["rev"], spec["old"]["file"])
    n = prep(repo, spec["new"]["rev"], spec["new"]["file"])
    # (1) data layout must be identical
    lo = class_layout(o, spec, repo, incdir)
    ln = class_layout(n, spec, repo, incdir)
    if lo is None or ln is None:
        return None, ["method:layout-unavailable"]
    if lo != ln:
        return None, ["method:layout-differs"]
    tried = ["method:layout-identical"]
    # (2)-(4) ctor + method + every observer must have identical canonical asm,
    # all at the SAME optimisation level.
    tu_o = make_method_tu(o, spec)
    tu_n = make_method_tu(n, spec)
    names = method_wrapper_names(spec)
    for level in ("O2", "O0", "Os"):
        a_o = compile_asm(tu_o, repo, incdir, level)
        a_n = compile_asm(tu_n, repo, incdir, level)
        if a_o is None or a_n is None:
            tried.append(f"method:{level}:compile-failed")
            continue
        why = None
        for nm in names:
            c_o = canonicalize(a_o, nm)
            c_n = canonicalize(a_n, nm)
            if c_o is None or c_n is None:
                why = f"{nm}:isolate-failed"
                break
            if c_o != c_n:
                why = f"{nm}:differ"
                break
        if why is None:
            return ({"verdict": "PROVEN_SAME",
                     "proof": "method asm-eq: layout+method+observers+ctor identical"},
                    tried)
        tried.append(f"method:{level}:{why}")
    return None, tried


def main():
    spec = json.load(open(sys.argv[1]))
    tried = []
    # Stateful-method specs: layout + ctor + method + observers asm-equality.
    if spec.get("kind") == "method":
        try:
            res, t = method_asm_eq(spec)
            tried += t
            if res:
                print(json.dumps(res))
                return
        except Exception as e:
            tried.append(f"method:error:{type(e).__name__}")
        print(json.dumps({"verdict": "unsupported", "tried": tried}))
        return
    # Method 1: identical normalized assembly
    try:
        res, t = asm_eq(spec)
        tried += t
        if res:
            print(json.dumps(res))
            return
    except Exception as e:
        tried.append(f"asm:error:{type(e).__name__}")
    # Method 2: z3 (narrow)
    try:
        res, t = z3_prove(spec)
        tried += t
        if res:
            print(json.dumps(res))
            return
    except Exception as e:
        tried.append(f"z3:error:{type(e).__name__}")
    print(json.dumps({"verdict": "unsupported", "tried": tried}))


if __name__ == "__main__":
    main()
