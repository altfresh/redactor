#!/usr/bin/env python3
"""End-to-end tests of redactor-live: one small program per kind of edit.

Each case builds a program, starts it under the engine, saves the edit and checks
that the engine swapped it in (or refused, for the reason it should), that what the
program prints is what a clean build of the same source prints, and that its state
(the lines beginning with #) went on instead of starting again.

  live_cases.py [--live PATH] [--work DIR] [--only REGEX] [-v]
"""
import argparse, json, os, re, select, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CXX = os.environ.get('LIVE_CXX', 'clang++-18')

MAIN = '''#include <cstdio>
void Show();
int main(int argc, char **argv)
{
  char line[64];
  if (argc > 1 && !freopen(argv[1], "w", stdout)) return 1;
  while (fgets(line, sizeof line, stdin)) { Show(); puts("."); fflush(stdout); }
}
'''
SHOW = '''#include <cstdio>
#include "a.hpp"
void Show()
{
  static int calls;
  printf("#%d\\n", ++calls);
  Print();
}
'''

CASES = []

def case(name, before, after, want='swapped', whole=None, note=None, std='c++20', flags=(), steps=None, deps=True, units=None, skips=None):
  """before, after: {file: text}; a file not in `after` stays. `want`: 'swapped', 'unchanged', 'bad-code'
  or 'needs-build: PART OF THE REASON'. `steps`: more (after, want, whole, note) to do after it.
  A step's files may have `None: seconds` in them: how long to wait before the save.
  `skips`: the files that must be known not to matter to a changed header, without compiling them; for a step
  it can be a fifth thing.
  `deps`: whether the build notes which headers each file includes ('own': only the project's). `units`: the files compiled, if not all .cpp."""
  files = {'main.cpp': MAIN, 'show.cpp': SHOW, 'a.hpp': '#pragma once\nvoid Print();\n', **before}
  CASES.append((name, files, [(after, want, whole, note, skips)] + list(steps or []), std, list(flags), deps, units))

def a(text): return {'a.cpp': '#include <cstdio>\n#include "a.hpp"\n' + text}

# ---- Function bodies.
case('body', a('void Print() { printf("one\\n"); }'), a('void Print() { printf("two\\n"); }'), whole=False)
case('body-static-state',
     a('static int Next() { static int n = 10; return ++n; }\nvoid Print() { printf("#%d\\n", Next()); printf("a\\n"); }'),
     a('static int Next() { static int n = 10; return ++n; }\nvoid Print() { printf("#%d\\n", Next()); printf("b\\n"); }'))
case('new-function', a('void Print() { printf("one\\n"); }'), a('static int Two() { return 2; }\nvoid Print() { printf("%d\\n", Two()); }'), whole=False)
case('comment', a('void Print() { printf("one\\n"); }'), a('void Print() { /* say */ printf("one\\n"); }'), 'unchanged')
case('error-then-fixed', a('void Print() { printf("one\\n"); }'), a('void Print() { printf("two\\n") }'), 'bad-code',
     steps=[(a('void Print() { printf("two\\n"); }'), 'swapped', None, None)])
case('function-try', a('struct T { int v; T(int x); };\nT::T(int x) try : v(x) { if (x) throw 4; } catch (int c) { printf("%d\\n", c); }\nvoid Print() { try { T t(1); } catch (int) { printf("out\\n"); } }'),
     a('struct T { int v; T(int x); };\nT::T(int x) try : v(x) { if (x) throw 4; } catch (int c) { printf("%d!\\n", c); }\nvoid Print() { try { T t(1); } catch (int) { printf("out\\n"); } }'))
case('byte-order-mark', {'a.cpp': '\ufeff' + a('void Print() { printf("1\\n"); }')['a.cpp']}, {'a.cpp': '\ufeff' + a('void Print() { printf("2\\n"); }')['a.cpp']})
IFS = 'int F(int x) {\n#if 1\n if (x) {\n#else\n if (!x) {\n#endif\n return %d; } return 2; }\nvoid Print() { printf("%%d\\n", F(1)); }'
case('braces-in-both-branches', a(IFS % 1), a(IFS % 3), whole=False)
GEN = '''#include <coroutine>
struct Gen { struct promise_type { int value; Gen get_return_object() { return {std::coroutine_handle<promise_type>::from_promise(*this)}; }
  std::suspend_always initial_suspend() { return {}; } std::suspend_always final_suspend() noexcept { return {}; }
  std::suspend_always yield_value(int v) { value = v; return {}; } void return_void() {} void unhandled_exception() {} };
  std::coroutine_handle<promise_type> h; int Next() { h.resume(); return h.promise().value; } };
Gen Count() { %s }
void Print() { static Gen held = Count(); int n = held.Next(); Gen fresh = Count(); fresh.Next(); printf("%%s %%d\\n", n %% 7 == 1 ? "held" : "broken", fresh.Next()); }'''
COUNT = 'long pad[6] = {1, 2, 3, 4, 5, 6}; for (int i = 0;; i++) { co_yield (int)(i * 7 + pad[0]); }'
COUNT_MORE = 'long big[40] = {48}; long pad[6] = {15, 2, 3, 4, 5, 6}; for (int i = 0;; i++) { co_yield (int)(i * 7 + pad[0]); big[1]++; co_yield (int)big[0]; }'
case('coroutine-held', a(GEN % COUNT), a(GEN % COUNT_MORE), note='coroutine',
     steps=[(a(GEN % COUNT.replace('{1,', '{8,')), 'swapped', None, 'coroutine')])
MACROS = '''#define NS_BEGIN namespace lib { namespace {
#define NS_END } }
#define API(type) __attribute__((noinline)) type
#define NOTHROW noexcept
NS_BEGIN
#ifdef __linux__
struct Text { const char *at; };
API(int) Length(Text t) NOTHROW
{
#if defined(NOTHING)
  return 0;
#else
  int n = %s; while (t.at[n]) n++; return n;
#endif
}
#endif
NS_END
void Print() { printf("%%d\\n", lib::Length({"a longer text"})); }'''
case('macro-heavy', a(MACROS % 0), a((MACROS % 0).replace('return n;', 'return n * 2;')), whole=False)
case('c++17', a('void Print() { printf("one\\n"); }'), a('void Print() { printf("two\\n"); }'), std='c++17')

# ---- What body-only edits must not get wrong.
case('line-numbers', a('int L() { return __LINE__; }\nvoid Print() { printf("%d\\n", L()); }'),
     a('\n\nint L() { return __LINE__; }\nvoid Print() { printf("%d\\n", L()); }'))
case('line-numbers-macro', a('#define HERE __LINE__\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'),
     a('#define HERE __LINE__\n\n\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'))
case('line-numbers-macro-late', a('int first;\n#define HERE __LINE__\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'),
     a('int first;\n#define HERE __LINE__\n\n\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'), whole=False)
case('counter-macro-late', a('int first;\n#define NEXT __COUNTER__\nint C() { return NEXT; }\nint D() { return NEXT; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'),
     a('int first;\n#define NEXT __COUNTER__\nint C() { return NEXT + NEXT; }\nint D() { return NEXT; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'), whole=True)
# The caller's line, without the caller naming anything that says so.
PLACE = '#pragma once\n#include <source_location>\nstruct Text { const char *text; int line; Text(const char *t, std::source_location at = std::source_location::current()) : text(t), line((int)at.line()) {} };\nvoid Log(Text text);\nvoid Print();\n'
case('callers-line-header', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\nvoid Print() { Log("a"); }')},
     a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\n\n\nvoid Print() { Log("a"); }'), whole=False)
case('callers-line-here', a('static int Line(int line = __builtin_LINE()) { return line; }\nvoid Print() { printf("%d\\n", Line()); }'),
     a('static int Line(int line = __builtin_LINE()) { return line; }\n\nvoid Print() { printf("%d\\n", Line()); }'), whole=False)
case('callers-line-field', {'a.hpp': '#pragma once\nstruct Mark { int line = __builtin_LINE(); };\nvoid Print();\n', **a('void Print() { Mark m{}; printf("%d\\n", m.line); }')},
     a('\n\nvoid Print() { Mark m{}; printf("%d\\n", m.line); }'), whole=False)
case('callers-line-last', {'a.hpp': '#pragma once\nvoid Print();\ninline int Line(int line = __builtin_LINE()) { return line; }\n', **a('int F() { return 1; }\nvoid Print() { printf("%d %d\\n", F(), Line()); }')},
     a('int F() {\n\n return 2; }\nvoid Print() { printf("%d %d\\n", F(), Line()); }'), whole=False)
case('callers-line-last-only-moved', {'a.hpp': '#pragma once\nvoid Print();\ninline int Line(int line = __builtin_LINE()) { return line; }\n', **a('void Print() { printf("%d\\n", Line()); }')},
     a('\n\nvoid Print() { printf("%d\\n", Line()); }'), whole=False)
# An inline function that is told its line has copies the fast tier doesn't compile.
case('callers-line-inline-moved', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\ninline void Say() { Log("a"); }\nvoid Print() { Say(); }')},
     a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\n\ninline void Say() { Log("a"); }\nvoid Print() { Say(); }'), whole=True)
case('callers-line-nobody-moved', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\nint F() { auto f = [] { return 1; }; return f(); }\nvoid Print() { printf("%d\\n", F()); }')},
     a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\n\nint F() { auto f = [] { return 1; }; return f(); }\nvoid Print() { printf("%d\\n", F()); }'), 'unchanged')
# What keeps ordinary edits fast. A rule for safety mustn't take the slow way because of what the library's headers have.
USUAL = '#include <string>\n#include <vector>\n#include <memory>\n#include <functional>\n#include <cassert>\n#include <algorithm>\n#include <map>\n' \
  'struct S { int v = 1; int Get() const { return v; } };\ntemplate <class T> T Twice(T x) { return x + x; }\nint Next(int x) { assert(x > 0); return x + 1; }\nstatic std::string Name(int x) {%s return std::to_string(x%s); }\n' \
  'int Sum(const std::vector<int> &all) { int sum = 0; for (int x : all) sum += x; return sum; }\nint Checked(int x) { assert(x); return Sum({x, Twice(x)}); }\nvoid Print() { std::function<int(int)> next = Next; printf("%%s %%d %%d\\n", Name(next(1)).c_str(), Checked(2), S().Get()); }'
for std in ('c++17', 'c++20'):
  case('fast-usual-headers-' + std[3:], a(USUAL % ('', '')), a(USUAL % ('\n  // more\n  x += 2;\n ', '')), whole=False, std=std, steps=[(a(USUAL % ('\n  // more\n  x += 2;\n ', ' + 1')), 'swapped', False, None)])
  case('fast-forced-inline-' + std[3:], a('#include <string>\n#define FORCE inline __attribute__((always_inline))\nFORCE int In(int x) { return x + 1; }\nint F(int x) { return In(x) + 1; }\nvoid Print() { printf("%d\\n", F(1)); }'),
       a('#include <string>\n#define FORCE inline __attribute__((always_inline))\nFORCE int In(int x) { return x + 1; }\nint F(int x) {\n  return In(x) + 2; }\nvoid Print() { printf("%d\\n", F(1)); }'), whole=False, std=std)
# Where a moved assert says it is.
LINE_OF = '#include <cassert>\n#define LINE_OF_ASSERT __builtin_LINE()\nint F() { return %s; }\nint Where() { return LINE_OF_ASSERT; }\nvoid Print() { printf("%%d %%d\\n", F(), Where()); }'
case('line-by-builtin-macro', a(LINE_OF % '1'), a(LINE_OF % '\n\n 2'), whole=False)
case('callers-line-not-moved', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\nvoid Print() { Log("a"); }')},
     a('void Log(Text t) { printf("%s: %d\\n", t.text, t.line); }\nvoid Print() { Log("b"); }'), whole=False)
case('counter', a('int C() { return __COUNTER__; }\nint D() { return __COUNTER__; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'),
     a('int C() { return __COUNTER__ + __COUNTER__; }\nint D() { return __COUNTER__; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'))
case('overload-removed', a('int F(int) { return 1; }\nint F(long) { return 2; }\nvoid Print() { printf("%d\\n", F(1)); }'),
     a('int F(long) { return 2; }\nvoid Print() { printf("%d\\n", F(1)); }'))
case('functions-swapped', a('int F(long) { return 1; }\nint G() { return F(1); }\nint F(int) { return 2; }\nvoid Print() { printf("%d\\n", G()); }'),
     a('int F(long) { return 1; }\nint F(int) { return 2; }\nint G() { return F(1); }\nvoid Print() { printf("%d\\n", G()); }'))
case('namespaces-swapped', a('namespace A { int G() { return 1; } } namespace B { int G() { return 2; } }\nvoid Print() { printf("%d %d\\n", A::G(), B::G()); }'),
     a('namespace A { int G() { return 2; } } namespace B { int G() { return 1; } }\nvoid Print() { printf("%d %d\\n", A::G(), B::G()); }'))
case('define-in-body', a('int F() {\n#define K 1\n return 0; }\nvoid Print() { printf("%d\\n", F() + K); }'),
     a('int F() {\n#define K 5\n return 0; }\nvoid Print() { printf("%d\\n", F() + K); }'))
case('static-local-init', a('int F() { static int n = 1; return n; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('int F() { static int n = 7; return n; }\nvoid Print() { printf("%d\\n", F()); }'), None)
case('static-local-type', a('int F() { static int n = 1; return n; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('int F() { static long n[4] = {1, 2, 3, 4}; return (int)n[3]; }\nvoid Print() { printf("%d\\n", F()); }'), None)
case('local-class-virtuals',
     a('int F() { struct B { virtual int g() { return 1; } }; B b; B *p = &b; return p->g(); }\nvoid Print() { printf("%d\\n", F()); }'),
     a('int F() { struct B { virtual int h() { return 5; } virtual int g() { return 1; } }; B b; B *p = &b; return p->g() * 10 + p->h(); }\nvoid Print() { printf("%d\\n", F()); }'), None)
case('new-function-taken', {**a('int Twice(int);\nvoid Print() { printf("%d\\n", 1); }'), 'b.cpp': 'int Twice(int x) { return x * 2; }\nint UseTwice() { return Twice(4); }\n'},
     a('int Twice(int);\nint Zwice(int x) { return x * 3; }\nvoid Print() { printf("%d\\n", Zwice(Twice(2))); }'))
case('optimized', a('static int F() { return 1; }\nvoid Print() { printf("%d\\n", F()); }'), a('static int F() { return 2; }\nvoid Print() { printf("%d\\n", F()); }'),
     'needs-build: -O2', flags=['-O2'])

# ---- Inline functions, templates, lambdas.
case('method-in-class', a('struct S { int n = 3; int Get() { return n; } };\nstatic S s;\nvoid Print() { printf("%d\\n", s.Get()); }'),
     a('struct S { int n = 3; int Get() { return n * 2; } };\nstatic S s;\nvoid Print() { printf("%d\\n", s.Get()); }'), whole=True)
case('method-added', a('struct S { int n = 3; int Get() { return n; } };\nstatic S s;\nvoid Print() { printf("%d\\n", s.Get()); }'),
     a('struct S { int n = 3; int Get() { return n; } int More() { return n + 1; } };\nstatic S s;\nvoid Print() { printf("%d\\n", s.More()); }'), whole=True)
case('template', a('template <class T> T Add(T a, T b) { return a + b; }\nvoid Print() { printf("%d %.1f\\n", Add(1, 2), Add(1.5, 2.0)); }'),
     a('template <class T> T Add(T a, T b) { return a + b + 1; }\nvoid Print() { printf("%d %.1f\\n", Add(1, 2), Add(1.5, 2.0)); }'), whole=True)
case('template-new-instance', a('template <class T> T Add(T a, T b) { return a + b; }\nvoid Print() { printf("%d\\n", Add(1, 2)); }'),
     a('template <class T> T Add(T a, T b) { return a + b; }\nvoid Print() { printf("%d %.1f\\n", Add(1, 2), Add(1.5, 2.0)); }'))
LAMBDA = 'static int (*hook)(int);\nstruct Keep { int (*f)(void *, int); void *d; };\n'
case('lambda', a('void Print() { int k = 2; auto f = [k](int x) { return x + k; }; printf("%d\\n", f(3)); }'),
     a('void Print() { int k = 2; auto f = [k](int x) { return x * k; }; printf("%d\\n", f(3)); }'))
case('lambda-kept', a(LAMBDA + 'void Print() { if (!hook) hook = [](int x) { return x + 1; }; printf("%d\\n", hook(3)); }'),
     a(LAMBDA + 'void Print() { if (!hook) hook = [](int x) { return x + 5; }; printf("%d\\n", hook(3)); }'))
case('lambda-inserted-before', a(LAMBDA + 'void Print() { if (!hook) hook = [](int x) { return x + 1; }; printf("%d\\n", hook(3)); }'),
     a(LAMBDA + 'void Print() { auto g = [](int x) { return x * 100; }; if (!hook) hook = [](int x) { return x + 1; }; printf("%d %d\\n", hook(3), g(2)); }'))
case('lambda-recaptured', a('void Print() { int k = 2; auto f = [k](int x) { return x + k; }; printf("%d\\n", f(3)); }'),
     a('void Print() { int k = 2, m = 5; auto f = [k, m](int x) { return x * k + m; }; printf("%d\\n", f(3)); }'), note='lambda')
ERASED = '''struct Task { virtual ~Task() {} virtual int Run() = 0; };
template <class F> struct TaskOf : Task { F f; TaskOf(F g) : f(g) {} int Run() override { return f(); } };
template <class F> Task *Make(F f) { return new TaskOf<F>(f); }
static Task *first;
'''
case('lambda-type-erased', a(ERASED + 'void Print() { int r = 1; Task *t = Make([r] { return r + 1; }); if (!first) first = t; printf("%d %d\\n", t->Run(), first->Run()); }'),
     a(ERASED + 'void Print() { int r = 1; Task *t = Make([r] { return r + 2; }); if (!first) first = t; printf("%d %d\\n", t->Run(), first->Run()); }'))
case('lambda-type-erased-recaptured', a(ERASED + 'void Print() { int r = 1; Task *t = Make([r] { return r + 1; }); printf("%d\\n", t->Run()); }'),
     a(ERASED + 'void Print() { int r = 1, q = 5; Task *t = Make([r, q] { return r + q; }); printf("%d\\n", t->Run()); }'), note='lambda')
case('thread-lambda', a('#include <thread>\nunsigned F() { unsigned r = 0; std::thread t([&] { r = 1; }); t.join(); return r; }\nvoid Print() { printf("%u\\n", F()); }'),
     a('#include <thread>\nunsigned F() { unsigned r = 0; std::thread t([&] { r = 2; }); t.join(); return r; }\nvoid Print() { printf("%u\\n", F()); }'))
FUNCTIONS = '#include <functional>\nvoid Print() { std::function<unsigned()> b = [] { return 2u; }, a = [] { return 1u; }%s; printf("%%u %%u%s\\n", b(), a()%s); }'
case('lambda-std-function-added', a(FUNCTIONS % ('', '', '')), a(FUNCTIONS % (', c = [] { return 5u; }', ' %u', ', c()')), whole=False)
HELD = '''#include <functional>
#include <string>
#include <vector>
static std::vector<std::function<unsigned()>> all;
unsigned F() { unsigned p = 7; std::string s = "a string that is long enough for the heap"; (void)s; all.push_back(%s);
  unsigned bad = 0; for (auto &c : all) { unsigned got = c(); bad += got != 7 && got != 42; } return bad; }
void Print() { printf("%%u\\n", F()); }'''
# The one that stays keeps the number it has, past one that is gone.
case('lambda-removed-before', a(LAMBDA + 'void Print() { auto g = [](int x) { return x * 100; }; if (!hook) hook = [](int x) { return x + 1; }; printf("%d %d\\n", hook(3), g(2)); }'),
     a(LAMBDA + 'void Print() { if (!hook) hook = [](int x) { return x + 1; }; printf("%d\\n", hook(3) * 2); }'), whole=False,
     steps=[(a(LAMBDA + 'void Print() { if (!hook) hook = [](int x) { return x + 6; }; printf("%d\\n", hook(3) * 2); }'), 'swapped', False, None)])
SWAPPED = '#include <functional>\nunsigned F() { std::function<unsigned()> %s; return a() * 10 + b(); }\nvoid Print() { printf("%%u\\n", F()); }'
case('lambda-order-swapped', a(SWAPPED % 'a = [] { return 1u; }, b = [] { return 2u; }'), a(SWAPPED % 'b = [] { return 2u; }, a = [] { return 1u; }'), whole=False,
     steps=[(a(SWAPPED % 'b = [] { return 2u; }, a = [] { return 1u; }, c = [] { return 5u; }'), 'swapped', False, None)])
case('lambda-held-recaptured', a(HELD % '[p] { return p; }'), a(HELD % '[s, p] { return p + s.size() * 0; }'), whole=False,
     steps=[(a(HELD % '[s] { return (unsigned)s.size() * 0 + 42; }'), 'swapped', None, 'lambda'), (a(HELD % '[p] { return p; }'), 'swapped', None, 'lambda'),
            (a('#define N 1\n' + HELD % '[p, s] { return p * N; }'), 'swapped', True, 'lambda')])
# The same lambda, but what's made from it is laid out another way.
case('template-of-lambda-field', a(ERASED + 'void Print() { int r = 1; if (!first) first = Make([r] { return r + 1; }); printf("%d\\n", first->Run()); }'),
     a(ERASED.replace('F f; TaskOf(F g) : f(g) {}', 'long pad = 0; F f; TaskOf(F g) : f(g) {}') + 'void Print() { int r = 1; if (!first) first = Make([r] { return r + 1; }); printf("%d\\n", first->Run()); }'), 'needs-build: TaskOf')
case('lambda-namespace-scope', a('static auto f = [](int x) { return x + 1; };\nvoid Print() { printf("%d\\n", f(3)); }'),
     a('static auto f = [](int x) { return x + 2; };\nvoid Print() { printf("%d\\n", f(3)); }'), whole=True)

# ---- Preprocessor lines, constants, variables, signatures.
case('macro', a('#define SIZE 3\nint F() { return SIZE; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('#define SIZE 4\nint F() { return SIZE; }\nvoid Print() { printf("%d\\n", F()); }'), whole=True)
case('include-added', a('void Print() { printf("%d\\n", 1); }'), a('#include <cstring>\nvoid Print() { printf("%d\\n", (int)strlen("four")); }'), whole=True)
case('constexpr', a('constexpr int K = 3;\nint F() { return K; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('constexpr int K = 4;\nint F() { return K; }\nvoid Print() { printf("%d\\n", F()); }'), whole=True)
case('const-table', a('static const int T[3] = {1, 2, 3};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d\\n", F(1)); }'),
     a('static const int T[3] = {1, 9, 3};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d\\n", F(1)); }'), whole=True)
case('const-table-longer', a('static const int T[] = {1, 2, 3};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d %d\\n", F(1), (int)sizeof T); }'),
     a('static const int T[] = {1, 9, 3, 4};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d %d\\n", F(3), (int)sizeof T); }'), whole=True)
case('static-signature', a('static int F(int a) { return a; }\nvoid Print() { printf("%d\\n", F(1)); }'),
     a('static int F(int a, int b) { return a + b; }\nvoid Print() { printf("%d\\n", F(1, 5)); }'), whole=True)
case('new-global', a('void Print() { printf("%d\\n", 1); }'), a('static int hidden = 42;\nvoid Print() { printf("%d\\n", hidden); }'), whole=True)
case('new-global-constructed', a('int Make() { return 6; }\nvoid Print() { printf("%d\\n", 1); }'),
     a('int Make() { return 6; }\nstruct P { int v; P() : v(Make() * 7) {} };\nstatic P p;\nvoid Print() { printf("%d\\n", p.v); }'), whole=True)
DYNAMIC = 'int Make() { return 6; }\nstruct P { int v; P(int x) : v(x) {} };\n'
case('constructed-moved', a(DYNAMIC + 'static P p =\n  Make();\nint k = 1;\nvoid Print() { printf("%d\\n", p.v + k); }'),
     a('\n\n' + DYNAMIC + 'static P p =\n  Make();\nint k = 1;\nint Two() { return 2; }\n#define N 3\nvoid Print() { printf("%d\\n", p.v + k + Two() * N); }'), whole=True)
case('constructed-changed', a(DYNAMIC + 'static P p = Make();\nvoid Print() { printf("%d\\n", p.v); }'),
     a(DYNAMIC + 'static P p = Make() + 1;\nvoid Print() { printf("%d\\n", p.v); }'), 'needs-build: p')
case('new-globals-order', a('int Make(int n) { static int all = 1; return all = all * 10 + n; }\nvoid Print() { printf("%d\\n", 1); }'),
     a('int Make(int n) { static int all = 1; return all = all * 10 + n; }\nint first = Make(1), second = Make(2);\nstatic int third =\n  Make(3);\nvoid Print() { printf("%d %d %d\\n", first, second, third); }'), whole=True)
case('header-inline-variable', {'a.hpp': '#pragma once\nvoid Print();\nint B();\n', **a('void Print() { printf("%d\\n", B()); }'), 'b.cpp': '#include "a.hpp"\nint B() { return 1; }\n'},
     {'a.hpp': '#pragma once\nvoid Print();\nint B();\ninline int Seed() { static int n = 40; return ++n; }\ninline int shared = Seed();\n',
      **a('void Print() { shared++; printf("%d\\n", B()); }'), 'b.cpp': '#include "a.hpp"\nint B() { return shared; }\n'}, whole=True)
ALWAYS = '#define FORCE __attribute__((always_inline))\nFORCE int In(int x) { return x + %d; }\n%sint F(int x) { return In(x); }\nint G(int x) { return F(x); }\nvoid Print() { printf("%%d\\n", G(1)); }'
case('always-inline', a(ALWAYS % (1, '')), a(ALWAYS % (2, '')), whole=True)
case('flatten', a(ALWAYS.replace('FORCE int In', 'int In') % (1, '__attribute__((flatten)) ')), a(ALWAYS.replace('FORCE int In', 'int In') % (2, '__attribute__((flatten)) ')), whole=True)
INLINED = '%sint F(int x) { return x + %d; }\nint G(int x) { %s return F(x); }\nvoid Print() { printf("%%d\\n", G(1)); }'
case('flatten-macro-header', {'a.hpp': '#pragma once\nvoid Print();\n#define HOT __attribute__((flatten))\n', **a(ALWAYS.replace('FORCE int In', 'int In') % (1, 'HOT '))}, a(ALWAYS.replace('FORCE int In', 'int In') % (2, 'HOT ')), whole=True)
case('flatten-header', {'a.hpp': '#pragma once\nvoid Print();\nint F(int x);\n__attribute__((flatten)) inline int G(int x) { return F(x); }\n', **a('int F(int x) { return x + 1; }\nvoid Print() { printf("%d\\n", G(1)); }')},
     a('int F(int x) { return x + 2; }\nvoid Print() { printf("%d\\n", G(1)); }'), whole=True)
case('fast-named-flatten', {'a.hpp': '#pragma once\nvoid Print();\nstruct Tree { int flatten() const { return 1; } };\n', **a('int flatten(const Tree &t) { return t.flatten(); }\nvoid Print() { printf("%d\\n", flatten(Tree())); }')},
     a('int flatten(const Tree &t) {\n  return t.flatten() + 1; }\nvoid Print() { printf("%d\\n", flatten(Tree())); }'), whole=False)
case('fast-line-macros', a('#include <cassert>\n#define CHECK(x) do { if (!(x)) printf("line %d\\n", __LINE__); } while (0)\n#define ID(x) x\nint F() { return 1; }\nint G() { CHECK(F() == 9); assert(F()); return ID(3); }\nvoid Print() { printf("%d %d\\n", F(), G()); }'),
     a('#include <cassert>\n#define CHECK(x) do { if (!(x)) printf("line %d\\n", __LINE__); } while (0)\n#define ID(x) x\nint F() {\n\n  return ID(2); }\nint G() { CHECK(F() == 9); assert(F()); return ID(3); }\nvoid Print() { printf("%d %d\\n", F(), G()); }'), whole=False)
case('inlined-call', a(INLINED % ('', 1, '[[clang::always_inline]]')), a(INLINED % ('', 2, '[[clang::always_inline]]')), whole=True)
case('inlined-call-macro', a(INLINED % ('int first;\n#define HOT [[clang::always_inline]]\n', 1, 'HOT')), a(INLINED % ('int first;\n#define HOT [[clang::always_inline]]\n', 2, 'HOT')), whole=True)
case('inlined-call-header', {'a.hpp': '#pragma once\nvoid Print();\nint F(int x);\ninline int G(int x) { [[clang::always_inline]] return F(x); }\n', **a('int F(int x) { return x + 1; }\nvoid Print() { printf("%d\\n", G(1)); }')},
     a('int F(int x) { return x + 2; }\nvoid Print() { printf("%d\\n", G(1)); }'), whole=True)
case('vector-initializer', a('#include <vector>\nstruct V { std::vector<unsigned> a, b; V(); };\nV::V() : a{1u}, b({2u, 3u}) { a.push_back(1); }\nvoid Print() { printf("%u\\n", V().a[1]); }'),
     a('#include <vector>\nstruct V { std::vector<unsigned> a, b; V(); };\nV::V() : a{1u}, b({2u, 3u}) { a.push_back(2); }\nvoid Print() { printf("%u\\n", V().a[1]); }'))
case('vector-whole', a('#include <vector>\n#define N 1\nvoid Print() { std::vector<unsigned> v{5u}; v.push_back(N); printf("%u\\n", v[1]); }'),
     a('#include <vector>\n#define N 2\nvoid Print() { std::vector<unsigned> v{5u}, w(v); w.push_back(N); printf("%u\\n", w[1]); }'), whole=True)
case('static-lambda-captures', a('int F() { static auto l = [a = 1](int x) { return x + a; }; return l(1); }\nvoid Print() { printf("%d\\n", F()); }'),
     a('int F() { static auto l = [a = 1, b = 2, c = 3](int x) { return x + a + b + c; }; return l(1); }\nvoid Print() { printf("%d\\n", F()); }'), None)
HALF = 'int F() { return %d; }\n__attribute__((patchable_function_entry(0))) int G() { return %d; }\nint H() { return %d; }\nvoid Print() { printf("%%d %%d %%d\\n", F(), G(), H()); }'
case('refused-changes-nothing', a(HALF % (1, 2, 3)), a(HALF % (4, 5, 6)), 'needs-build: no patchable entry',
     steps=[(a(HALF % (4, 2, 6)), 'swapped', None, None)])
case('function-removed', a('static int F() { return 1; }\nint G() { return 2; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('int G() { return 2; }\nvoid Print() { printf("%d\\n", G()); }'), whole=True)
case('removed-but-used', {**a('int G() { return 2; }\nvoid Print() { printf("1\\n"); }'), 'b.cpp': 'int G();\nint H() { return G(); }\n'},
     a('void Print() { printf("1\\n"); }'), 'needs-build: another file uses it')
case('enum-value-added', a('enum E { A, B };\nint F(int e) { switch (e) { case A: return 1; case B: return 2; } return 0; }\nvoid Print() { printf("%d\\n", F(B)); }'),
     a('enum E { A, B, C };\nint F(int e) { switch (e) { case A: return 1; case B: return 2; case C: return 3; } return 0; }\nvoid Print() { printf("%d\\n", F(C)); }'), whole=True)
# Types that clang writes alike. Nothing about them changed, so it must swap; or the one that isn't looked at first did.
POOL = '#define SAID "%s"\n#define PAGE %d\ntemplate <int SIZE> struct Pool { enum { PER = PAGE / SIZE }; char items[4]; int Per() { return PER; } };\nstatic Pool<120> a;\nstatic Pool<80> b;\nvoid Print() { printf(SAID " %%d %%d\\n", a.Per(), b.Per()); }'
case('unnamed-enum-instantiations', a(POOL % ('one', 4096)), a(POOL % ('two', 4096)), whole=True)
case('unnamed-enum-instantiations-changed', a(POOL % ('one', 4096)), a(POOL % ('one', 8192)), 'needs-build: PER')
POOL_80 = 'template <int SIZE> struct Pool { enum { PER = 4096 / SIZE }; };\ntemplate <> struct Pool<80> { enum { PER = %d }; };\nstatic int per[] = {Pool<120>::PER, Pool<80>::PER};\nvoid Print() { printf("%%d %%d\\n", per[0], Pool<80>::PER); }'
case('unnamed-enum-one-changed', a(POOL_80 % 51), a(POOL_80 % 52), 'needs-build: Pool<80>')
case('unnamed-enum-namespaces', a('#define K 1\nnamespace x { enum { N = 1 }; }\nnamespace y { enum { N = 2 }; }\nvoid Print() { printf("%d %d %d\\n", K, x::N, y::N); }'),
     a('#define K 2\nnamespace x { enum { N = 1 }; }\nnamespace y { enum { N = 2 }; }\nvoid Print() { printf("%d %d %d\\n", K, x::N, y::N); }'), whole=True)
case('unnamed-enum-first-added', a('enum { A, B };\nstatic int now = B;\nvoid Print() { printf("%d\\n", now == B); }'),
     a('enum { Z, A, B };\nstatic int now = B;\nvoid Print() { printf("%d\\n", now == B); }'), 'needs-build: and is now')
NESTED = '#define K %d\nint F() { struct A { struct N { int x; }; }; struct B { struct N { int x%s; }; }; static A::N a; static B::N b; return (int)(sizeof a + sizeof b) + K; }\nvoid Print() { printf("%%d\\n", F()); }'
case('local-types-alike', a(NESTED % (1, ', y')), a(NESTED % (2, ', y')), whole=True)
case('local-types-alike-changed', a(NESTED % (1, ', y')), a(NESTED % (1, ', y, z')), 'needs-build: ')
# The changed one is now like the other of its name, so comparing it with that one says nothing. What `b` points to is as it was.
HIDDEN = 'int F() { struct A { struct N { int y; }; }; struct B { struct N { int %sy; }; }; static void *a, *b;\n  if (!b) { a = new A::N{7}; B::N *n = new B::N(); n->y = 2; b = n; }\n  return ((A::N *)a)->y * 10 + ((B::N *)b)->y; }\nvoid Print() { printf("%%d\\n", F()); }'
case('local-types-alike-hidden', a(HIDDEN % 'x, '), a(HIDDEN % ''), 'needs-build: ')
BOXES = '#define K %d\ntemplate <class T> struct Box { T value; };\nint F() { struct L { int x; }; static Box<L> b{{1}}; return b.value.x; }\nint G() { struct L { long x, y; }; static Box<L> b{{2, 3}}; return (int)b.value.y; }\nvoid Print() { printf("%%d %%d %%d\\n", K, F(), G()); }'
case('templates-of-local-types', a(BOXES % 1), a(BOXES % 2), whole=True)
UNNAMED = 'struct S { struct { int %s; } *at; S() : at(new __typeof__(*at){1, 2}) {} };\nstatic S s;\nvoid Print() { printf("%%d\\n", s.at->a * 10 + s.at->b); }'
case('unnamed-struct-same-size', a(UNNAMED % 'a, b'), a(UNNAMED % 'b, a'), 'needs-build: S')
# Definitions made by a macro, as test frameworks do: a class, a variable that registers it, and the function.
TESTS = """#include <vector>
struct Test { virtual ~Test() {} virtual const char *Name() const = 0; virtual int Run() = 0; int line = 0; };
static std::vector<Test *> &All() { static std::vector<Test *> all; return all; }
static bool Register(Test *test, int line) { test->line = line; All().push_back(test); return true; }
#define TEST(A, b) class A##b##_Test : public Test { const char *Name() const override { return #A "." #b; } int Run() override; }; \\
  static bool A##b##_registered = Register(new A##b##_Test, 0); int A##b##_Test::Run()
%s
void Print() { for (Test *test : All()) printf("%%s %%d\\n", test->Name(), test->Run()); }
"""
ONE, TWO = 'TEST(A, one) { return %d; }\n', 'TEST(A, two) { static int calls; return [](int x) { return x * %d; }(++calls > 0); }\n'
case('macro-function-edited', a(TESTS % (ONE % 1 + TWO % 2)), a(TESTS % (ONE % 3 + TWO % 2)), whole=False, steps=[(a(TESTS % (ONE % 3 + TWO % 4)), 'swapped', False, None)])
case('macro-function-added', a(TESTS % (ONE % 1)), a(TESTS % (ONE % 1 + TWO % 2)), whole=False,
     steps=[(a(TESTS % (ONE % 5 + TWO % 2)), 'swapped', False, None), (a(TESTS % (ONE % 5 + TWO % 3)), 'swapped', False, None), (a('#define K 1\n' + TESTS % (ONE % 6 + TWO % 3)), 'swapped', True, None)])
case('macro-function-removed', a(TESTS % (ONE % 1 + TWO % 2)), a(TESTS % (ONE % 1)), 'needs-build: ')
# Its name says where it is, so one that moves is another function: calls to the old name must not stay.
BY_LINE = '#define JOIN2(a, b) a##b\n#define JOIN(a, b) JOIN2(a, b)\n#define DO(x) static int JOIN(Do, __LINE__)(); static int (*held)() = JOIN(Do, __LINE__); static int JOIN(Do, __LINE__)()\n%sDO(1) { return %d; }\nvoid Print() { printf("%%d\\n", held()); }'
case('macro-function-by-line', a(BY_LINE % ('', 1)), a(BY_LINE % ('\n', 2)), None)
# The body is in a lambda, next to a function that is only the macro's.
IN_LAMBDA = '#define RUN(name) static int name##_id() { return 7; } static int (*name)(int) = [](int x) -> int\nRUN(first) { return x + %d; };\nvoid Print() { printf("%%d %%d\\n", first(1), first_id()); }'
case('macro-lambda', a(IN_LAMBDA % 1), a(IN_LAMBDA % 2), None)
# What it adds is a better match for a call the program has.
TAKEN = 'static int Twice(long x) { return (int)x * 2; }\n#define FUNCTION(name) static int name\n#define WHOLE(name) static int name(int x)\n%sint F() { return Twice(4); }\nvoid Print() { printf("%%d\\n", F()); }'
case('macro-name-taken', a(TAKEN % ''), a(TAKEN % 'FUNCTION(Twice)(int x) { return x * 3; }\n'), None)
case('macro-name-taken-whole', a(TAKEN % ''), a(TAKEN % 'WHOLE(Twice) { return x * 3; }\n'), None)
# A header where only comments changed: nothing to compile, unless something in it says its line.
NOTED = '#pragma once\n#include <cassert>\nvoid Print();\n%sinline int Get() { %sreturn %s; }\n'
case('header-only-comments', {'a.hpp': NOTED % ('', '', 3), **a('void Print() { printf("%d\\n", Get()); }')}, {'a.hpp': NOTED % ('// about\n// it\n', '', 3)}, 'unchanged',
     steps=[(a('void Print() { printf("%d!\\n", Get()); }'), 'swapped', False, None), ({'a.hpp': NOTED % ('// about\n', '', 4)}, 'swapped', True, None)])
case('header-comment-line', {'a.hpp': NOTED % ('', '', '__LINE__'), **a('void Print() { printf("%d\\n", Get()); }')}, {'a.hpp': NOTED % ('// about\n// it\n', '', '__LINE__')}, whole=True)
case('header-comment-assert', {'a.hpp': NOTED % ('', 'static int one = 1; assert(one); ', 3), **a('void Print() { printf("%d\\n", Get()); }')}, {'a.hpp': NOTED % ('// about\n// it\n', 'static int one = 1; assert(one); ', 3)}, whole=True)
AHEAD = '#define K %d\nstatic auto twice = [](int x) { return x * 2; };\nint F() { static int calls = 10; return ++calls; }\nvoid Print() { auto add = [](int x) { return x + %d; }; printf("#%%d\\n", F()); printf("%%d %%d\\n", twice(K), add(1)); }'
case('prepared-while-idle', a(AHEAD % (1, 1)), a(AHEAD % (1, 2)), whole=False,
     steps=[({None: 3, **a(AHEAD % (2, 2))}, 'swapped', True, None), ({None: 3, **a(AHEAD % (2, 3))}, 'swapped', False, None), ({None: 1.2, **a(AHEAD % (3, 4))}, 'swapped', True, None)])
# ---- Files a changed header can't matter to aren't compiled.
SKIP = '#pragma once\n#include <vector>\nvoid Print();\nint B();\n#define JOIN(a, b) a##b\nstruct Base { virtual int Kind() { return 1; } };\nstruct S : Base {\n  int Old(long x) const { return (int)x; }\n%s};\n%s'
def skip(name, b, before, after, want, skips, b_top='', **more):
  case('skip-' + name, {'a.hpp': SKIP % before, **a('void Print() { S s; printf("%d %d %d\\n", s.Old(1), s.Kind(), B()); }'), 'b.cpp': '#include <stack>\n#include <vector>\n#include "a.hpp"\n' + b_top + 'int B() { S s; ' + b + ' }\n'},
       {'a.hpp': SKIP % after}, want, skips=skips, **more)
NEW = '  int Fresh() const { return %d; }\n'
skip('nobody-uses', 'return s.Old(2);', ('', ''), (NEW % 5, ''), 'unchanged', ['b.cpp', 'show.cpp'])
skip('one-uses', 'return s.Fresh();', (NEW % 5, ''), (NEW % 6, ''), 'swapped', ['a.cpp', 'show.cpp'], whole=True,
     steps=[(a('void Print() { S s; printf("%d %d %d\\n", s.Fresh(), s.Kind(), B()); }'), 'swapped', None, None), ({'a.hpp': SKIP % (NEW % 7, '')}, 'swapped', True, None, ['show.cpp'])])
# The skipped file's compiler has read the header as it was.
skip('then-used', 'return s.Old(2);', ('', ''), (NEW % 5, ''), 'unchanged', None,
     steps=[({'b.cpp': '#include <stack>\n#include <vector>\n#include "a.hpp"\nint B() { S s; return s.Fresh(); }\n'}, 'swapped', None, None), (a('void Print() { S s; printf("%d %d %d\\n", s.Fresh() + 1, s.Kind(), B()); }'), 'swapped', None, None)])
skip('comment-between', 'return s.Fresh();', (NEW % 5, 'inline int G() { return 1; }\n'), (NEW % 6, '// more\ninline int G() { return 1; }\n'), 'swapped', ['a.cpp', 'show.cpp'])
skip('macro', 'return LIMIT;', ('', '#define LIMIT 4\n'), ('', '#define LIMIT 5\n'), 'swapped', ['a.cpp', 'show.cpp'])
skip('does-not-compile', 'return s.Old(2);', ('', ''), ('  int Fresh() const { return nothing; }\n', ''), 'bad-code', None)
skip('better-overload', 'return s.Old(2);', ('', ''), ('  int Old(int x) const { return x * 100; }\n', ''), 'swapped', ['show.cpp'])
skip('overrides', 'return s.Old(2);', ('', ''), ('  int Kind() { return 2; }\n', ''), None, [])
skip('pasted-name', 'return s.JOIN(Fre, sh)();', (NEW % 5, ''), (NEW % 6, ''), 'swapped', ['a.cpp', 'show.cpp'])
skip('through-library', 'std::stack<int, Items> all; all.push(1); return total;', ('', 'inline int total;\nstruct Items : std::vector<int> { void push_back(int x) { total = x; } };\n'), ('', 'inline int total;\nstruct Items : std::vector<int> { void push_back(int x) { total = x * 2; } };\n'), None, [])
skip('loop', 'int sum = 0; for (int x : Loop()) sum += x; return sum;', ('', 'inline int items[2] = {1, 2};\nstruct Loop { int *begin() { return items; } int *end() { return items + 2; } };\n'), ('', 'inline int items[2] = {1, 2};\nstruct Loop { int *begin() { return items + 1; } int *end() { return items + 2; } };\n'), 'swapped', [])
skip('says-line', 'return Where();', ('', 'inline int Where() { return __LINE__; }\n'), (NEW % 5, 'inline int Where() { return __LINE__; }\n'), 'swapped', [])
skip('own-deps', 'return s.Fresh();', (NEW % 5, ''), (NEW % 6, ''), 'swapped', [], deps='own')
# A function that never returns goes on with its old code, and the user is told.
LOOPS = '#include <thread>\n#include <unistd.h>\nstatic void Loop() { for (;;) usleep(%d); }\nvoid Print() { static bool once = [] { std::thread(Loop).detach(); return true; }(); usleep(20000); printf("%%d\\n", once); }'
case('running-function', a(LOOPS % 1000), a(LOOPS % 2000), note='seems to be running')
case('initial-value-untouched', a('int limit = 5;\nvoid Print() { printf("%d\\n", limit); }'), a('int limit = 6;\nvoid Print() { printf("%d\\n", limit); }'), whole=True)
case('initial-value-used', a('int limit = 5;\nvoid Print() { limit++; printf("#%d\\n", 1); }'), a('int limit = 9;\nvoid Print() { limit++; printf("#%d\\n", 1); }'),
     'needs-build: limit')
case('field-added', a('struct S { int a = 1; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a); }'),
     a('struct S { int a = 1; int b = 2; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a + s.b); }'), 'needs-build: S')
case('virtual-added', a('struct S { virtual int F() { return 1; } };\nstatic S s;\nvoid Print() { S *p = &s; printf("%d\\n", p->F()); }'),
     a('struct S { virtual int G() { return 3; } virtual int F() { return 1; } };\nstatic S s;\nvoid Print() { S *p = &s; printf("%d\\n", p->F()); }'), 'needs-build: S')
TLS = 'static int Init() { return 7; }\n%sthread_local int t = Init();\nint Other() { return t; }\nint F() { return t + %d; }\nvoid Print() { printf("%%d %%d\\n", F(), Other()); }'
case('thread-local-dynamic', a(TLS % ('', 1)), a(TLS % ('', 2)), whole=False)
case('thread-local-dynamic-static', a(TLS % ('static ', 1)), a(TLS % ('static ', 2)), whole=False,
     steps=[(a('#define N 5\n' + (TLS % ('static ', 2)).replace('t + 2', 't + N')), 'swapped', True, None)])
FIRST = 'static int Init() { return 7; }\n%sthread_local int t = Init();\nint F() { return %s; }\nvoid Print() { printf("%%d\\n", F()); }'
case('thread-local-first-use', a(FIRST % ('', '1')), a(FIRST % ('', 't')))
case('thread-local-first-use-static', a(FIRST % ('static ', '1')), a(FIRST % ('static ', 't')), 'needs-build: `t` for the first time')
case('thread-local-changed', a('thread_local int t = 1;\nvoid Print() { printf("%d\\n", t); }'), a('thread_local int t = 2;\nvoid Print() { printf("%d\\n", t); }'), 'needs-build: ')
case('enum-renumbered', a('enum E { A, B };\nstatic E e = B;\nvoid Print() { printf("%d\\n", e); }'), a('enum E { N, A, B };\nstatic E e = B;\nvoid Print() { printf("%d\\n", e); }'), 'needs-build: ')
case('main', {**a('void Print() { printf("1\\n"); }')}, {'main.cpp': MAIN.replace('puts(".")', 'puts(",")')}, 'needs-build: main')
case('field-then-body', a('struct S { int a = 1; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a); }'),
     a('struct S { int a = 1; int b = 2; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a + s.b); }'), 'needs-build: S',
     steps=[(a('struct S { int a = 1; int b = 2; };\nstatic S s;\nvoid Print() { printf("%d!\\n", s.a + s.b); }'), 'needs-build: S', None, None),
            (a('struct S { int a = 1; };\nstatic S s;\nvoid Print() { printf("%d!\\n", s.a); }'), 'swapped', None, None)])

# ---- Headers and several files.
H = '#pragma once\nvoid Print();\n'
TWO = {'b.cpp': '#include "a.hpp"\nint B() { return Inline() * 10; }\n'}
case('header-inline', {'a.hpp': H + 'inline int Inline() { return 1; }\nint B();\n', **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO},
     {'a.hpp': H + 'inline int Inline() { return 2; }\nint B();\n'}, whole=True)
case('header-constant', {'a.hpp': H + 'constexpr int K = 1;\ninline int Inline() { return K; }\nint B();\n', **a('void Print() { printf("%d %d\\n", K, B()); }'), **TWO},
     {'a.hpp': H + 'constexpr int K = 7;\ninline int Inline() { return K; }\nint B();\n'}, whole=True)
case('header-field', {'a.hpp': H + 'struct S { int a = 1; };\ninline int Inline() { return 1; }\nint B();\n', **a('static S s;\nvoid Print() { printf("%d\\n", s.a); }'), **TWO},
     {'a.hpp': H + 'struct S { int z = 4; int a = 1; };\ninline int Inline() { return 1; }\nint B();\n'}, 'needs-build: S')
case('header-comment', {'a.hpp': H, **a('void Print() { printf("1\\n"); }')}, {'a.hpp': H + '// more\n'}, 'unchanged')
HI = lambda n: {'a.hpp': H + f'inline int Inline() {{ return {n}; }}\nint B();\n'}
case('header-no-deps', {**HI(1), **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO}, HI(2), whole=True, deps=False,
     steps=[(a('void Print() { printf("%d %d!\\n", Inline(), B()); }'), 'swapped', None, None), (HI(3), 'swapped', True, None)])
case('header-no-deps-with-body', {**HI(1), **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO}, {**HI(2), **a('void Print() { printf("%d %d!\\n", Inline(), B()); }')}, whole=True, deps=False)
case('lambda-outside-after-body', a('static auto f = [](int x) { return x + 1; };\nint G() { return 1; }\nstatic auto h = [](int x) { return x * 9; };\nvoid Print() { printf("%d %d %d\\n", f(3), G(), h(2)); }'),
     a('static auto f = [](int x) { return x + 1; };\nint G() { auto k = [] { return 4; }; return k(); }\nstatic auto h = [](int x) { return x * 9; };\nvoid Print() { printf("%d %d %d\\n", f(3), G(), h(2)); }'), whole=False,
     steps=[(a('static auto f = [](int x) { return x + 2; };\nint G() { auto k = [] { return 4; }; return k(); }\nstatic auto h = [](int x) { return x * 8; };\nvoid Print() { printf("%d %d %d\\n", f(3), G(), h(2)); }'), 'swapped', True, None)])
# One file that includes the others: Redactor is built like this.
UNITY = {'show.cpp': '', 'unity.cpp': '#include "one.inc.cpp"\n#include "two.inc.cpp"\n#include "three.inc.cpp"\n', 'one.inc.cpp': SHOW + 'static int One() { return 1; }\n',
         'two.inc.cpp': '#include "a.hpp"\nstruct Two { int v = 2; int Get() { return v; } };\nstatic Two two;\nint TwoF() { return two.Get() + One(); }\n',
         'three.inc.cpp': '#include <cstdio>\nvoid Print() { printf("%d %d\\n", One(), TwoF()); }\n'}
def unity(name, old, new, **more):
  text = UNITY[name]
  assert old in text
  return {name: text.replace(old, new)}
case('unity-first', UNITY, unity('one.inc.cpp', 'return 1;', 'return 5;'), whole=False, units=['main.cpp', 'unity.cpp'],
     steps=[(unity('two.inc.cpp', '+ One()', '* One()'), 'swapped', False, None), (unity('three.inc.cpp', '%d %d', '%d, %d'), 'swapped', False, None)])
case('unity-inline', UNITY, unity('two.inc.cpp', 'return v;', 'return v * 10;'), whole=True, units=['main.cpp', 'unity.cpp'],
     steps=[(unity('three.inc.cpp', '%d %d', '%d, %d'), 'swapped', None, None), (unity('one.inc.cpp', 'return 1;', 'return 5;'), 'swapped', None, None)])
case('unity-new-function-used-later', UNITY, unity('one.inc.cpp', 'static int One()', 'int Zero() { return 100; }\nstatic int One()'), whole=False, units=['main.cpp', 'unity.cpp'],
     steps=[(unity('three.inc.cpp', 'One(), TwoF()', 'Zero(), TwoF()'), 'swapped', None, None)])
case('unity-two-files', UNITY, {**unity('one.inc.cpp', 'return 1;', 'return 5;'), **unity('three.inc.cpp', '%d %d', '%d, %d')}, units=['main.cpp', 'unity.cpp'])
case('unity-header', UNITY, {'a.hpp': '#pragma once\nvoid Print();\ninline int Extra() { return 9; }\n', **unity('two.inc.cpp', '+ One()', '* Extra()')}, whole=True, units=['main.cpp', 'unity.cpp'])
# A part of a unity file with parts of its own, one of them not guarded, found by way of -I, and not compiled.
NESTED = {'show.cpp': '', 'main.cpp': MAIN, 'unity.cpp': '#include "group.inc.cpp"\n#include "sub/last.inc.cpp"\nint Tail() { return 7; }\n',
          'group.inc.cpp': '#pragma once\n#include "a.hpp"\n#include "leaf.inc.cpp"\n#ifdef NEVER\n#include "never.inc.cpp"\n#else\n#include "bare.inc.cpp"\n#endif\nint Group() { return Leaf() + Bare(); }\n',
          'leaf.inc.cpp': '#pragma once\nstatic int leaf_calls;\nstatic int Leaf() { leaf_calls++; return 1; }\n', 'bare.inc.cpp': 'static int Bare() { return 10; }\n',
          'never.inc.cpp': 'static int Bare() { return 11; }\n',
          'dir/sub/last.inc.cpp': '#include <cstdio>\nint Tail();\nvoid Print() { printf("#%d\\n", leaf_calls + 1); printf("%d %d\\n", Group(), Tail()); }\nvoid Show() { static int calls; printf("#%d\\n", ++calls); Print(); }\n'}
def nested(name, old, new):
  assert old in NESTED[name]
  return {name: NESTED[name].replace(old, new)}
NESTED_AS = dict(units=['main.cpp', 'unity.cpp'], flags=['-I../src/dir'])
case('unity-nested', NESTED, nested('leaf.inc.cpp', 'return 1;', 'return 5;'), whole=False, **NESTED_AS,
     steps=[(nested('bare.inc.cpp', '10', '20'), 'swapped', False, None), (nested('group.inc.cpp', '+ Bare', '* Bare'), 'swapped', False, None),
            (nested('dir/sub/last.inc.cpp', '%d %d', '%d, %d'), 'swapped', False, None), (nested('unity.cpp', 'return 7', 'return 8'), 'swapped', False, None),
            (nested('never.inc.cpp', '11', '12'), 'unchanged', None, None)])
case('unity-nested-whole', NESTED, nested('leaf.inc.cpp', 'static int leaf_calls;', 'static int leaf_calls, more = 3;') | nested('unity.cpp', 'return 7', 'return 8'), whole=True, **NESTED_AS,
     steps=[(nested('bare.inc.cpp', 'static int Bare() { return 10; }', 'static int ten = 30;\nstatic int Bare() { return ten; }'), 'swapped', True, None),
            (nested('group.inc.cpp', '+ Bare()', '* Bare()'), 'swapped', None, None), (nested('unity.cpp', 'return 7', 'return 9'), 'swapped', None, None),
            (nested('bare.inc.cpp', 'static int Bare() { return 10; }', 'static int ten = 30, two = 2;\nstatic int Bare() { return ten * two; }'), 'swapped', True, None)])
case('unity-part-named-twice', {**NESTED, 'unity.cpp': '#include "leaf.inc.cpp"\n' + NESTED['unity.cpp']}, nested('leaf.inc.cpp', 'return 1;', 'return 5;'), whole=False, **NESTED_AS)
case('unity-part-twice', {**UNITY, 'unity.cpp': '#define NAME First\n#include "each.inc.cpp"\n#undef NAME\n#define NAME Second\n#include "each.inc.cpp"\n#undef NAME\n' + UNITY['unity.cpp'],
      'each.inc.cpp': 'static int NAME() { return __LINE__ * 2; }\n', 'three.inc.cpp': '#include <cstdio>\nvoid Print() { printf("%d %d\\n", First(), Second()); }\n'},
     {'each.inc.cpp': 'static int NAME() { return __LINE__ * 3; }\n'}, whole=True, units=['main.cpp', 'unity.cpp'])
# Functions whose type their body says: read only if something wanted uses them, by whatever way.
DEDUCED = '#include <functional>\nstatic auto Unused(int x)\n{\n  std::function<int(int)> f = [](int y) { return y; };\n  return f(x);\n}\nstatic auto Base() { return 2.5; }\nstatic auto Next() { return Base() * 2; }\n#define NEXT Next()\nstatic auto &Kept() { static int kept = 40; return ++kept; }\n' \
          'static int By(int x) { return x + (int)NEXT; }\nvoid Print() { printf("%d %d %d\\n", By(1), Unused(3), (int)Fetch(Tag()) + By(0)); printf("#%d\\n", Kept()); }'
DEDUCED_H = {'a.hpp': '#pragma once\nvoid Print();\nstruct Tag {};\ntemplate <class T> long Get(T, ...) { return 1; }\ntemplate <class T> long Fetch(T t) { return Get(t); }\n'}
case('deduced-types', {**DEDUCED_H, **a(DEDUCED)}, a(DEDUCED.replace('return x + (int)', 'return x * 7 + (int)')), whole=False,
     steps=[(a(DEDUCED.replace('Print() { ', 'Print() {\n  printf("more\\n"); ')), 'swapped', False, None),
            (a(DEDUCED.replace('Base() { return 2.5; }', 'Base() { return 7; }')), 'swapped', True, None),
            (a(DEDUCED.replace('Base() { return 2.5; }', 'Base() { return 7; }').replace('return x + (int)', 'return x * 5 + (int)')), 'swapped', False, None)])
case('deduced-type-found-by-argument', {**DEDUCED_H, **a('static auto Get(Tag) { return 20l; }\nvoid Print() { printf("%ld\\n", Fetch(Tag())); }')},
     a('static auto Get(Tag) { return 20l; }\nvoid Print() { printf("%ld!\\n", Fetch(Tag())); }'), whole=False)
# mold puts all of an object's symbols under its file's name, not only the static ones; both have a Helper().
case('same-file-name', {**a('int X();\nint Y();\nvoid Print() { printf("%d %d\\n", X(), Y()); }'), 'x/part.cpp': 'static int Helper() { return 100; }\nint X() { return Helper(); }\n',
      'y/part.cpp': 'static int Helper() { return 1; }\nint Y1() { return 1; }\nint Y2() { return 2; }\nint Y3() { return 3; }\nint Y4() { return 4; }\nint Y() { return Helper() + Y1(); }\n'},
     {'y/part.cpp': 'static int Helper() { return 1; }\nint Y1() { return 1; }\nint Y2() { return 2; }\nint Y3() { return 3; }\nint Y4() { return 4; }\nint Y() { return Helper() + Y2(); }\n'}, whole=False,
     units=['main.cpp', 'show.cpp', 'a.cpp', 'x/part.cpp', 'y/part.cpp'], flags=['-fuse-ld=mold'],
     steps=[({'x/part.cpp': 'static int Helper() { return 200; }\nint X() { return Helper(); }\n'}, 'swapped', False, None)])
case('type-after-parameters', a('struct T { int v = 1; auto Get() const -> int; };\nauto T::Get() const -> int { return v; }\nstatic auto Twice(int x) -> int { return x * 2; }\nauto Unused() -> const char * { return "a"; }\nvoid Print() { printf("%d %d\\n", T().Get(), Twice(4)); }'),
     a('struct T { int v = 1; auto Get() const -> int; };\nauto T::Get() const -> int { return v + 5; }\nstatic auto Twice(int x) -> int { return x * 3; }\nauto Unused() -> const char * { return "a"; }\nvoid Print() { printf("%d %d\\n", T().Get(), Twice(4)); }'), whole=False,
     steps=[(a('struct T { int v = 1; auto Get() const -> int; };\nauto T::Get() const -> int { return v + 5; }\nstatic auto Twice(int x) -> long { return x * 3 + (1l << 40); }\nauto Unused() -> const char * { return "a"; }\nvoid Print() { printf("%d %ld\\n", T().Get(), Twice(4)); }'), 'swapped', True, None)])
case('assert-below-type-after-parameters', a('#include <cassert>\nint F(int x) { return x; }\nauto G(int x) -> int { assert(x); return x; }\nvoid Print() { printf("%d %d\\n", F(1), G(2)); }'),
     a('#include <cassert>\nint F(int x) {\n  return x + 1; }\nauto G(int x) -> int { assert(x); return x; }\nvoid Print() { printf("%d %d\\n", F(1), G(2)); }'), whole=False)
case('source-in-two-units', {**a('#include "part.cpp"\nint B();\nvoid Print() { printf("%d %d\\n", Part(), B()); }'), 'b.cpp': '#include "part.cpp"\nint B() { return Part() * 2; }\n', 'part.cpp': 'static int Part() { return 1; }\n'},
     {'part.cpp': 'static int Part() { return 5; }\n'})
case('signature-across-files', {'a.hpp': H + 'int Sum(int);\n', **a('void Print() { printf("%d\\n", Sum(1)); }'), 'b.cpp': '#include "a.hpp"\nint Sum(int a) { return a; }\n'},
     {'a.hpp': H + 'int Sum(int, int);\n', **a('void Print() { printf("%d\\n", Sum(1, 4)); }'), 'b.cpp': '#include "a.hpp"\nint Sum(int a, int b) { return a + b; }\n'}, whole=True)
case('header-then-body', {'a.hpp': H + 'inline int Inline() { return 1; }\nint B();\n', **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO},
     {'a.hpp': H + 'inline int Inline() { return 2; }\nint B();\n'},
     steps=[(a('void Print() { printf("%d %d!\\n", Inline(), B()); }'), 'swapped', None, None),
            ({'a.hpp': H + 'inline int Inline() { return 3; }\nint B();\n'}, 'swapped', None, None)])


class Failed(Exception): pass


def compile_all(dir, files, std, flags, objects, deps=True, units=None):
  src = os.path.join(dir, 'src')
  units, commands, running = units or sorted(f for f in files if f.endswith('.cpp')), [], []
  os.makedirs(objects, exist_ok=True)
  for unit in units:
    obj = os.path.join(objects, unit + '.o')
    os.makedirs(os.path.dirname(obj), exist_ok=True)
    command = [CXX, '-std=' + std, '-g', '-fpatchable-function-entry=5', *flags, '-I', src, *(['-MMD' if deps == 'own' else '-MD', '-MF', obj + '.d'] if deps else []), '-o', obj, '-c', os.path.join(src, unit)]
    commands.append({'directory': objects, 'file': os.path.join(src, unit), 'output': obj, 'arguments': command})
    running.append(subprocess.Popen(command, stderr=subprocess.PIPE, text=True, cwd=objects))
  for process in running:
    error = process.communicate()[1]
    if process.returncode: raise Failed('the clean build failed: ' + error[:600])
  exe = os.path.join(objects, 'program')
  subprocess.run([CXX, *(f for f in flags if f.startswith('-fuse-ld')), *(c['output'] for c in commands), '-o', exe], check=True)
  json.dump(commands, open(os.path.join(objects, 'compile_commands.json'), 'w'))
  return exe


def write(dir, files):
  for name, text in files.items():
    os.makedirs(os.path.dirname(os.path.join(dir, 'src', name)), exist_ok=True)
    with open(os.path.join(dir, 'src', name), 'w') as out: out.write(text)


class Live:
  def __init__(self, options, dir, exe, warm):
    self.events, self.pending, self.answers = [], b'', b''
    fifo = os.path.join(dir, 'answers')
    os.mkfifo(fifo)
    self.fifo = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)
    self.stderr = open(os.path.join(dir, 'stderr'), 'w')
    self.process = subprocess.Popen([options.live, '-p', os.path.dirname(exe), '-s', os.path.join(dir, 'src'), '--no-build', '--json', *(['--check-skips'] if options.check_skips else []),
                                     '--warm', os.path.join(dir, 'src', warm), exe, fifo], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.stderr)
    if self.event(20)['event'] != 'running': raise Failed('the engine did not start: ' + str(self.events))

  def event(self, timeout):
    """The next one, or {} if there is none in that time."""
    end = time.monotonic() + timeout
    while b'\n' not in self.pending:
      left = end - time.monotonic()
      if left <= 0 or not select.select([self.process.stdout], [], [], left)[0]: return {'event': ''}
      got = os.read(self.process.stdout.fileno(), 65536)
      if not got: return {'event': 'ended', 'detail': str(self.process.wait())}
      self.pending += got
    line, self.pending = self.pending.split(b'\n', 1)
    try: self.events.append(json.loads(line))
    except ValueError: raise Failed('the engine printed: ' + line.decode(errors='replace')[:200])
    return self.events[-1]

  def show(self):
    try:
      self.process.stdin.write(b'r\n')
      self.process.stdin.flush()
    except BrokenPipeError: raise Failed('the engine has ended')
    end = time.monotonic() + 10
    while not self.answers.endswith(b'.\n'):
      if time.monotonic() > end: raise Failed(f'the program does not answer: {self.events[-1]}')
      if select.select([self.fifo], [], [], 0.05)[0]:
        got = os.read(self.fifo, 65536)
        self.answers += got
        if not got:
          event = self.event(0.05)
          if event['event'] in ('exited', 'ended'): raise Failed(f'the program ended: {event.get("detail")}')
    text, self.answers = self.answers[:-2].decode(), b''
    return text

  def close(self):
    if self.process.poll() is None:
      self.process.terminate()
      try: self.process.wait(5)
      except subprocess.TimeoutExpired: self.process.kill(); self.process.wait()
    self.process.stdin.close(); self.process.stdout.close(); self.stderr.close()
    os.close(self.fifo)


def plain(text): return [line for line in text.splitlines() if not line.startswith('#')]
def state(text): return [line for line in text.splitlines() if line.startswith('#')]


def play(options, name, files, steps, std, flags, deps, units):
  dir = os.path.join(options.work, name)
  shutil.rmtree(dir, ignore_errors=True)
  write(dir, files)
  exe = compile_all(dir, files, std, flags, os.path.join(dir, 'obj'), deps, units)
  live = Live(options, dir, exe, units[-1] if units else 'a.cpp')
  seen = []
  try:
    calls = 1
    shown = live.show()
    if state(shown)[:1] != ['#1']: raise Failed('the first answer is odd: ' + shown)
    for number, (after, want, whole, note, *more) in enumerate(steps):
      time.sleep(after.get(None, 0))
      after = {f: t for f, t in after.items() if f is not None}
      files = {**files, **after}
      changed = {f: t for f, t in after.items()}
      write(dir, changed)
      waiting = {os.path.join(dir, 'src', f) for f in changed}
      event = {}
      while waiting:
        next_event = live.event(60)
        if next_event['event'] in ('', 'ended', 'exited'): raise Failed(f'no answer to the save: {next_event}')
        if next_event.get('file') not in waiting: continue
        waiting.discard(next_event['file'])
        # On a busy machine two files may be noticed one after the other: the first save takes in both.
        if not (next_event['event'] == 'unchanged' and event.get('event') == 'swapped'): event = next_event
      said = event['event'] + (': ' + event.get('detail', '') if event.get('detail') else '')
      seen.append(f"{said.splitlines()[0]} ({'whole' if event.get('whole') else 'bodies'}, {event.get('ms', 0) - event.get('waitMs', 0):.0f} ms)" + (' because: ' + event['wholeBecause'].splitlines()[0] if event.get('wholeBecause') else '') + ''.join(' note: ' + n for n in event.get('notes', [])))
      if want is None:
        if event['event'] not in ('swapped', 'needs-build'): raise Failed('expected swapped or needs-build')
      else:
        kind, _, reason = want.partition(': ')
        if event['event'] != kind or reason not in said: raise Failed(f'expected {want}')
      if whole is not None and event['event'] == 'swapped' and bool(event.get('whole')) != whole: raise Failed('it took the ' + ('fast' if whole else 'slow') + ' way')
      skipped = sorted(os.path.basename(u['file']) for u in event.get('units', []) if u.get('skipped'))
      if skipped: seen[-1] += ' skipped: ' + ' '.join(skipped)
      if 'BY MISTAKE' in said: raise Failed('a file was skipped that changed')
      if more and more[0] is not None and skipped != sorted(more[0]): raise Failed(f'it skipped {skipped} instead of {sorted(more[0])}')
      if note and not any(note in n for n in event.get('notes', [])): raise Failed('no note about: ' + note)

      calls += 1
      before, shown = shown, live.show()
      if f'#{calls}' not in state(shown): raise Failed(f'state was lost: call {calls} says {state(shown)}')
      if event['event'] in ('swapped', 'unchanged'):
        clean = compile_all(dir, files, std, flags, os.path.join(dir, f'clean{number}'), units=units)
        expected = subprocess.run([clean], input='r\n', capture_output=True, text=True, timeout=10).stdout[:-2]
        if plain(shown) != plain(expected): raise Failed(f'the program prints {plain(shown)}, a clean build {plain(expected)}')
        moved = [line for line in state(shown) if line in state(expected)]
        if moved: raise Failed(f'state started again: {moved}')
      elif plain(shown) != plain(before): raise Failed(f'it was refused, but the output changed: {plain(before)} -> {plain(shown)}')
  except Failed as failed:
    return str(failed), seen
  finally:
    live.close()
  if not options.keep: shutil.rmtree(dir, ignore_errors=True)
  return None, seen


def main():
  p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
  p.add_argument('--live', default=os.path.join(ROOT, 'build-live/live/redactor-live'))
  p.add_argument('--work', default=os.path.join(ROOT, 'build-live-work/engine/cases'))
  p.add_argument('--only', default='')
  p.add_argument('--check-skips', action='store_true', help='have the engine compare what it could skip as well, and fail if that changed')
  p.add_argument('--keep', action='store_true')
  p.add_argument('-v', action='store_true')
  options = p.parse_args()
  failures, ran, start = 0, 0, time.monotonic()
  for name, files, steps, std, flags, deps, units in CASES:
    if not re.search(options.only, name): continue
    ran += 1
    try: why, seen = play(options, name, files, steps, std, flags, deps, units)
    except Failed as failed: why, seen = str(failed), []
    failures += why is not None
    if why or options.v:
      print(('FAIL ' if why else 'ok   ') + name + (': ' + why if why else ''), flush=True)
      for line in seen: print('       ' + line[:260], flush=True)
  print(f'{ran - failures} of {ran} passed in {time.monotonic() - start:.0f} s')
  return 1 if failures or not ran else 0


if __name__ == '__main__': sys.exit(main())
