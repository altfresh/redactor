#!/usr/bin/env python3
"""End-to-end tests of redactor-live: one small program per kind of edit.

Each case builds a program, starts it under the engine, saves the edit and checks
that the engine swapped it in (or refused, for the reason it should), that what the
program prints is what a clean build of the same source prints, and that its state
(the lines beginning with #) went on instead of starting again.

  live_cases.py [--live PATH] [--work DIR] [--only REGEX] [-v]
"""
import argparse, json, os, re, select, shlex, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CXX = os.environ.get('LIVE_CXX', 'clang++-23')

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

def case(name, before, after, want='swapped', note=None, std='c++20', flags=(), steps=None, deps=True, units=None, build=False):
  """before, after: {file: text}; a file not in `after` stays. `want`: 'swapped', 'unchanged', 'bad-code'
  or 'needs-build: PART OF THE REASON'. `steps`: more (after, want, note) to do after it.
  A step's files may have `None: seconds` in them: how long to wait before the save.
  `build`: (true, or what to run before the build) what can't be swapped in is built, so `want` can be 'restarted' or 'build-failed' instead of 'needs-build'.
  `deps`: whether the build notes which headers each file includes ('own': only the project's). `units`: the files compiled, if not all .cpp."""
  files = {'main.cpp': MAIN, 'show.cpp': SHOW, 'a.hpp': '#pragma once\nvoid Print();\n', **before}
  CASES.append((name, files, [(after, want, note)] + list(steps or []), std, list(flags), deps, units, build))

def a(text): return {'a.cpp': '#include <cstdio>\n#include "a.hpp"\n' + text}

# ---- Function bodies.
case('body', a('void Print() { printf("one\\n"); }'), a('void Print() { printf("two\\n"); }'))
case('body-static-state',
     a('static int Next() { static int n = 10; return ++n; }\nvoid Print() { printf("#%d\\n", Next()); printf("a\\n"); }'),
     a('static int Next() { static int n = 10; return ++n; }\nvoid Print() { printf("#%d\\n", Next()); printf("b\\n"); }'))
case('new-function', a('void Print() { printf("one\\n"); }'), a('static int Two() { return 2; }\nvoid Print() { printf("%d\\n", Two()); }'))
case('comment', a('void Print() { printf("one\\n"); }'), a('void Print() { /* say */ printf("one\\n"); }'), 'unchanged')
case('error-then-fixed', a('void Print() { printf("one\\n"); }'), a('void Print() { printf("two\\n") }'), 'bad-code',
     steps=[(a('void Print() { printf("two\\n"); }'), 'swapped', None)])
case('function-try', a('struct T { int v; T(int x); };\nT::T(int x) try : v(x) { if (x) throw 4; } catch (int c) { printf("%d\\n", c); }\nvoid Print() { try { T t(1); } catch (int) { printf("out\\n"); } }'),
     a('struct T { int v; T(int x); };\nT::T(int x) try : v(x) { if (x) throw 4; } catch (int c) { printf("%d!\\n", c); }\nvoid Print() { try { T t(1); } catch (int) { printf("out\\n"); } }'))
case('byte-order-mark', {'a.cpp': '\ufeff' + a('void Print() { printf("1\\n"); }')['a.cpp']}, {'a.cpp': '\ufeff' + a('void Print() { printf("2\\n"); }')['a.cpp']})
IFS = 'int F(int x) {\n#if 1\n if (x) {\n#else\n if (!x) {\n#endif\n return %d; } return 2; }\nvoid Print() { printf("%%d\\n", F(1)); }'
case('braces-in-both-branches', a(IFS % 1), a(IFS % 3))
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
     steps=[(a(GEN % COUNT.replace('{1,', '{8,')), 'swapped', 'coroutine')])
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
case('macro-heavy', a(MACROS % 0), a((MACROS % 0).replace('return n;', 'return n * 2;')))
case('c++17', a('void Print() { printf("one\\n"); }'), a('void Print() { printf("two\\n"); }'), std='c++17')

# Types without a name, told apart by where they are and what they have: clang doesn't write either.
ALIKE = 'template <class T> struct Box { T t{}; };\nstruct A { struct { int v = 7; } in; };\nstruct B { struct { float v = 7; } in; };\nstruct C { struct { int v = 7; } in; struct { float v = 7; } other; };\n'
UNNAMED = lambda type: a(ALIKE + 'void Print() { static Box<%s> s; printf("%%d\\n", (int)s.t.v); }' % type)
case('unnamed-in-template-other-class', UNNAMED('decltype(A::in)'), UNNAMED('decltype(B::in)'), 'needs-build')
case('unnamed-in-template-same-class', UNNAMED('decltype(C::in)'), UNNAMED('decltype(C::other)'), 'needs-build')
case('unnamed-in-template-same', UNNAMED('decltype(A::in)'), {'a.cpp': '\n\n' + UNNAMED('decltype(A::in)')['a.cpp'].replace('%d', '%d!')}, 'swapped')
case('unnamed-enum-in-template', a('template <class T> struct Box { T t{}; };\nstruct A { enum { X, Y } one; enum { Z, W } two; };\nvoid Print() { static Box<decltype(A::one)> s; printf("%d\\n", (int)s.t); }'),
     a('template <class T> struct Box { T t{}; };\nstruct A { enum { X, Y } one; enum { Z, W } two; };\nvoid Print() { static Box<decltype(A::two)> s; printf("%d!\\n", (int)s.t); }'), 'needs-build')
UNNAMED_POINTER = lambda type: a(ALIKE + 'void Print() { static %s from; static decltype(from) *s = &from; printf("%%d\\n", (int)s->v); }' % type)
case('unnamed-pointer-other-class', UNNAMED_POINTER('decltype(A::in)'), UNNAMED_POINTER('decltype(B::in)'), 'needs-build')
UNNAMED_CAPTURE = lambda type: a(ALIKE + 'void Print() { static Box<%s> b; static auto held = [c = b] { return (int)c.t.v; }; printf("%%d\\n", held()); }' % type)
case('unnamed-captured-other-class', UNNAMED_CAPTURE('decltype(A::in)'), UNNAMED_CAPTURE('decltype(B::in)'), 'needs-build')

# A function that uses a global made from a lambda: clang numbers those as it comes to them, and in a patch
# the first could be taken for another one of the program.
GLOBAL_LAMBDAS = lambda text: a('#include <functional>\nstatic std::function<int(int)> one = [](int x) { return x + 1; };\nstatic std::function<int(int)> two = [](int x) { return x * 100; };\n'
                                'static std::function<int(int)> three = [](int x) { return x * 7000; };\nint First() { return one(1); }\nint Second() { %s }\nvoid Print() { printf("%%d %%d %%d\\n", First(), Second(), three(1)); }' % text)
case('global-lambda-of-another', GLOBAL_LAMBDAS('return two(2);'), GLOBAL_LAMBDAS('return two(2) + 5;'),
     steps=[(GLOBAL_LAMBDAS('auto more = [](int x) { return x * 3; }; return two(2) + more(1);'), 'swapped', None), (GLOBAL_LAMBDAS('auto more = [](int x) { return x * 4; }; return three(2) + two(1) + more(1);'), 'swapped', None)])
case('global-lambda-in-unity', {'a.cpp': '#include "a.hpp"\n#include "p1.cpp"\n#include "p2.cpp"\n', 'p1.cpp': '#include <cstdio>\n#include <functional>\nstatic std::function<int(int)> one = [](int x) { return x + 1; };\nint First() { return one(1); }\n',
      'p2.cpp': 'static std::function<int(int)> two = [](int x) { return x * 100; };\nvoid Print() { printf("%d %d\\n", First(), two(2)); }\n'},
     {'p2.cpp': 'static std::function<int(int)> two = [](int x) { return x * 100; };\nvoid Print() { printf("%d %d!\\n", First(), two(2)); }\n'}, units=['main.cpp', 'show.cpp', 'a.cpp'])

# Lambdas from outside the edited function, used in it: their numbers in the program aren't known.
OUTSIDE = '#include <cstdio>\nstatic auto one = [](int x) { return x + 1; };\nstatic auto two = [](int x) { return x * 100; };\nint First() { return one(1); }\ntemplate <class F> int Apply(F f) { return f(3); }\ntemplate <class F> struct Has { F f; int Go() { return f(4); } };\nstatic int made = 0;\nstatic auto Make() { auto a = [](int x) { return x - 9; }; made = a(1); return [](int x) { return x * 7; }; }\nint Third() { return Make()(1) + made; }\n'
OUTSIDE_CALL = lambda text: a(OUTSIDE + 'void Print() { printf("%%d %%d\\n", First() + Third(), %s); }' % text)
case('outside-lambda', OUTSIDE_CALL('two(2)'), OUTSIDE_CALL('two(2) + 5'), 'needs-build: from outside')
case('outside-lambda-by-template', OUTSIDE_CALL('Apply(two)'), OUTSIDE_CALL('Apply(two) + 5'), 'needs-build: from outside')
case('outside-lambda-in-type', OUTSIDE_CALL('Has<decltype(two)>{two}.Go()'), OUTSIDE_CALL('Has<decltype(two)>{two}.Go() + 5'), 'needs-build: from outside')
case('outside-lambda-template-argument', OUTSIDE_CALL('1'), OUTSIDE_CALL('Apply<int (*)(int)>(two)'), 'needs-build: from outside')
case('outside-lambda-returned', OUTSIDE_CALL('Make()(5)'), OUTSIDE_CALL('Make()(5) + 5'), 'needs-build: from outside')
case('outside-lambda-not-used', OUTSIDE_CALL('First()'), OUTSIDE_CALL('First() + 5'))
case('outside-lambda-and-own', OUTSIDE_CALL('[](int x) { return x; }(2)'), OUTSIDE_CALL('[](int x) { return x + 1; }(2)'))

case('outside-lambda-in-global', a('#include <cstdio>\n#include <functional>\nstatic auto one = [](int x) { return x + 1; };\nstatic std::function<int(int)> two = [](int x) { return x * 100; };\nint First() { return one(1); }\nvoid Print() { printf("%d\\n", First()); }'),
     a('#include <cstdio>\n#include <functional>\nstatic auto one = [](int x) { return x + 1; };\nstatic std::function<int(int)> two = [](int x) { return x * 100; };\nint First() { return one(1); }\nvoid Print() { printf("%d %d\\n", First(), two(3)); }'))
UNNAMED = lambda text: a('#include <cstdio>\nstatic struct { int n = 1; int Go() { return n; } } one;\nstatic struct { int n = 2; int Go() { return n * 100; } } two;\nint First() { return one.Go(); }\nvoid Print() { printf("%%d %%d\\n", First(), %s); }' % text)
case('outside-unnamed-type', UNNAMED('two.Go()'), UNNAMED('two.Go() + 5'), 'needs-build: from outside')
case('outside-unnamed-type-field', UNNAMED('two.n'), UNNAMED('two.n + 5'))

# ---- What can't be swapped in is built, and the program restarted.
ONE_B = {**a('int B();\nvoid Print() { printf("%d\\n", B()); }'), 'b.cpp': '#include "a.hpp"\nint B() { return 1; }\n'}
B_CPP = lambda text: {'b.cpp': '#include "a.hpp"\n' + text}
case('build-global', ONE_B, B_CPP('int more = 4;\nint B() { return more; }\n'), 'restarted', build=True,
     steps=[(B_CPP('int more = 4;\nint B() { return more + 1; }\n'), 'swapped', None), (B_CPP('int more = 5;\nint B() { return more + 1; }\n'), 'restarted', None)])
case('build-header', {**ONE_B, 'a.hpp': '#pragma once\nvoid Print();\nstruct S { int a = 1; };\n', **B_CPP('static S s;\nint B() { return s.a; }\n')},
     {'a.hpp': '#pragma once\nvoid Print();\nstruct S { int z = 3, a = 2; };\n'}, 'restarted', build=True,
     steps=[(B_CPP('static S s;\nint B() { return s.a + s.z; }\n'), 'swapped', None)])
case('build-fails', ONE_B, B_CPP('int more = ;\nint B() { return more; }\n'), 'build-failed: expected expression', build=True,
     steps=[(a('int B();\nvoid Print() { printf("%d!\\n", B()); }'), 'build-failed', None), (B_CPP('int B() { return 1; }\n'), 'swapped', None)])
case('build-leaves-something-running', ONE_B, B_CPP('int more = 4;\nint B() { return more; }\n'), 'restarted', build='(sleep 100 &) ; ')
case('build-not-for-a-typo', ONE_B, B_CPP('int B() { return x; }\n'), "bad-code: b.cpp:2:18: error: use of undeclared identifier 'x'", build=True,
     steps=[(B_CPP('int B() { return 2; }\n'), 'swapped', None)])
# Several files at once.
case('two-files', ONE_B, {**a('int B();\nvoid Print() { printf("%d!\\n", B()); }'), **B_CPP('int B() { return 2; }\n')})
case('two-files-one-refused', ONE_B, {**a('int B();\nvoid Print() { printf("%d!\\n", B()); }'), **B_CPP('int more = 2;\nint B() { return more; }\n')}, 'needs-build: b.cpp')

# ---- What body-only edits must not get wrong.
case('line-numbers', a('int L() { return __LINE__; }\nvoid Print() { printf("%d\\n", L()); }'),
     a('\n\nint L() { return __LINE__; }\nvoid Print() { printf("%d\\n", L()); }'))
case('line-numbers-macro', a('#define HERE __LINE__\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'),
     a('#define HERE __LINE__\n\n\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'))
case('line-numbers-macro-late', a('int first;\n#define HERE __LINE__\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'),
     a('int first;\n#define HERE __LINE__\n\n\nint L() { return HERE; }\nvoid Print() { printf("%d\\n", L()); }'))
case('counter-macro-late', a('int first;\n#define NEXT __COUNTER__\nint C() { return NEXT; }\nint D() { return NEXT; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'),
     a('int first;\n#define NEXT __COUNTER__\nint C() { return NEXT + NEXT; }\nint D() { return NEXT; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'), 'needs-build: __COUNTER__')
# The caller's line, without the caller naming anything that says so.
PLACE = '#pragma once\n#include <source_location>\nstruct Text { const char *text; int line; Text(const char *t, std::source_location at = std::source_location::current()) : text(t), line((int)at.line()) {} };\nvoid Log(Text text);\nvoid Print();\n'
case('callers-line-header', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\nvoid Print() { Log("a"); }')},
     a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\n\n\nvoid Print() { Log("a"); }'))
case('callers-line-here', a('static int Line(int line = __builtin_LINE()) { return line; }\nvoid Print() { printf("%d\\n", Line()); }'),
     a('static int Line(int line = __builtin_LINE()) { return line; }\n\nvoid Print() { printf("%d\\n", Line()); }'))
case('callers-line-field', {'a.hpp': '#pragma once\nstruct Mark { int line = __builtin_LINE(); };\nvoid Print();\n', **a('void Print() { Mark m{}; printf("%d\\n", m.line); }')},
     a('\n\nvoid Print() { Mark m{}; printf("%d\\n", m.line); }'))
case('callers-line-last', {'a.hpp': '#pragma once\nvoid Print();\ninline int Line(int line = __builtin_LINE()) { return line; }\n', **a('int F() { return 1; }\nvoid Print() { printf("%d %d\\n", F(), Line()); }')},
     a('int F() {\n\n return 2; }\nvoid Print() { printf("%d %d\\n", F(), Line()); }'))
case('callers-line-last-only-moved', {'a.hpp': '#pragma once\nvoid Print();\ninline int Line(int line = __builtin_LINE()) { return line; }\n', **a('void Print() { printf("%d\\n", Line()); }')},
     a('\n\nvoid Print() { printf("%d\\n", Line()); }'))
# An inline function that is told its line has copies the fast tier doesn't compile.
case('callers-line-inline-moved', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\ninline void Say() { Log("a"); }\nvoid Print() { Say(); }')},
     a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\n\ninline void Say() { Log("a"); }\nvoid Print() { Say(); }'), 'needs-build: moved')
case('callers-line-nobody-moved', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\nint F() { auto f = [] { return 1; }; return f(); }\nvoid Print() { printf("%d\\n", F()); }')},
     a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\n\nint F() { auto f = [] { return 1; }; return f(); }\nvoid Print() { printf("%d\\n", F()); }'), 'unchanged')
# What keeps ordinary edits fast. A rule for safety mustn't take the slow way because of what the library's headers have.
USUAL = '#include <string>\n#include <vector>\n#include <memory>\n#include <functional>\n#include <cassert>\n#include <algorithm>\n#include <map>\n' \
  'struct S { int v = 1; int Get() const { return v; } };\ntemplate <class T> T Twice(T x) { return x + x; }\nint Next(int x) { assert(x > 0); return x + 1; }\nstatic std::string Name(int x) {%s return std::to_string(x%s); }\n' \
  'int Sum(const std::vector<int> &all) { int sum = 0; for (int x : all) sum += x; return sum; }\nint Checked(int x) { assert(x); return Sum({x, Twice(x)}); }\nvoid Print() { std::function<int(int)> next = Next; printf("%%s %%d %%d\\n", Name(next(1)).c_str(), Checked(2), S().Get()); }'
for std in ('c++17', 'c++20'):
  case('fast-usual-headers-' + std[3:], a(USUAL % ('', '')), a(USUAL % ('\n  // more\n  x += 2;\n ', '')), std=std, steps=[(a(USUAL % ('\n  // more\n  x += 2;\n ', ' + 1')), 'swapped', None)])
  case('fast-forced-inline-' + std[3:], a('#include <string>\n#define FORCE inline __attribute__((always_inline))\nFORCE int In(int x) { return x + 1; }\nint F(int x) { return In(x) + 1; }\nvoid Print() { printf("%d\\n", F(1)); }'),
       a('#include <string>\n#define FORCE inline __attribute__((always_inline))\nFORCE int In(int x) { return x + 1; }\nint F(int x) {\n  return In(x) + 2; }\nvoid Print() { printf("%d\\n", F(1)); }'), std=std)
# Where a moved assert says it is.
LINE_OF = '#include <cassert>\n#define LINE_OF_ASSERT __builtin_LINE()\nint F() { return %s; }\nint Where() { return LINE_OF_ASSERT; }\nvoid Print() { printf("%%d %%d\\n", F(), Where()); }'
case('line-by-builtin-macro', a(LINE_OF % '1'), a(LINE_OF % '\n\n 2'))
case('callers-line-not-moved', {'a.hpp': PLACE, **a('void Log(Text t) { printf("%s %d\\n", t.text, t.line); }\nvoid Print() { Log("a"); }')},
     a('void Log(Text t) { printf("%s: %d\\n", t.text, t.line); }\nvoid Print() { Log("b"); }'))
case('counter', a('int C() { return __COUNTER__; }\nint D() { return __COUNTER__; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'),
     a('int C() { return __COUNTER__ + __COUNTER__; }\nint D() { return __COUNTER__; }\nvoid Print() { printf("%d %d\\n", C(), D()); }'), 'needs-build: __COUNTER__')
case('overload-removed', a('int F(int) { return 1; }\nint F(long) { return 2; }\nvoid Print() { printf("%d\\n", F(1)); }'),
     a('int F(long) { return 2; }\nvoid Print() { printf("%d\\n", F(1)); }'), 'needs-build: signature')
case('functions-swapped', a('int F(long) { return 1; }\nint G() { return F(1); }\nint F(int) { return 2; }\nvoid Print() { printf("%d\\n", G()); }'),
     a('int F(long) { return 1; }\nint F(int) { return 2; }\nint G() { return F(1); }\nvoid Print() { printf("%d\\n", G()); }'), 'needs-build: moved')
case('namespaces-swapped', a('namespace A { int G() { return 1; } } namespace B { int G() { return 2; } }\nvoid Print() { printf("%d %d\\n", A::G(), B::G()); }'),
     a('namespace A { int G() { return 2; } } namespace B { int G() { return 1; } }\nvoid Print() { printf("%d %d\\n", A::G(), B::G()); }'))
case('define-in-body', a('int F() {\n#define K 1\n return 0; }\nvoid Print() { printf("%d\\n", F() + K); }'),
     a('int F() {\n#define K 5\n return 0; }\nvoid Print() { printf("%d\\n", F() + K); }'), 'needs-build: preprocessor line')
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
     a('struct S { int n = 3; int Get() { return n * 2; } };\nstatic S s;\nvoid Print() { printf("%d\\n", s.Get()); }'), 'needs-build: declaration outside')
case('method-added', a('struct S { int n = 3; int Get() { return n; } };\nstatic S s;\nvoid Print() { printf("%d\\n", s.Get()); }'),
     a('struct S { int n = 3; int Get() { return n; } int More() { return n + 1; } };\nstatic S s;\nvoid Print() { printf("%d\\n", s.More()); }'), 'needs-build: declaration outside')
case('template', a('template <class T> T Add(T a, T b) { return a + b; }\nvoid Print() { printf("%d %.1f\\n", Add(1, 2), Add(1.5, 2.0)); }'),
     a('template <class T> T Add(T a, T b) { return a + b + 1; }\nvoid Print() { printf("%d %.1f\\n", Add(1, 2), Add(1.5, 2.0)); }'), 'needs-build: declaration outside')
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
case('lambda-std-function-added', a(FUNCTIONS % ('', '', '')), a(FUNCTIONS % (', c = [] { return 5u; }', ' %u', ', c()')))
HELD = '''#include <functional>
#include <string>
#include <vector>
static std::vector<std::function<unsigned()>> all;
unsigned F() { unsigned p = 7; std::string s = "a string that is long enough for the heap"; (void)s; all.push_back(%s);
  unsigned bad = 0; for (auto &c : all) { unsigned got = c(); bad += got != 7 && got != 42; } return bad; }
void Print() { printf("%%u\\n", F()); }'''
# The one that stays keeps the number it has, past one that is gone.
case('lambda-removed-before', a(LAMBDA + 'void Print() { auto g = [](int x) { return x * 100; }; if (!hook) hook = [](int x) { return x + 1; }; printf("%d %d\\n", hook(3), g(2)); }'),
     a(LAMBDA + 'void Print() { if (!hook) hook = [](int x) { return x + 1; }; printf("%d\\n", hook(3) * 2); }'),
     steps=[(a(LAMBDA + 'void Print() { if (!hook) hook = [](int x) { return x + 6; }; printf("%d\\n", hook(3) * 2); }'), 'swapped', None)])
SWAPPED = '#include <functional>\nunsigned F() { std::function<unsigned()> %s; return a() * 10 + b(); }\nvoid Print() { printf("%%u\\n", F()); }'
case('lambda-order-swapped', a(SWAPPED % 'a = [] { return 1u; }, b = [] { return 2u; }'), a(SWAPPED % 'b = [] { return 2u; }, a = [] { return 1u; }'),
     steps=[(a(SWAPPED % 'b = [] { return 2u; }, a = [] { return 1u; }, c = [] { return 5u; }'), 'swapped', None)])
case('lambda-held-recaptured', a(HELD % '[p] { return p; }'), a(HELD % '[s, p] { return p + s.size() * 0; }'),
     steps=[(a(HELD % '[s] { return (unsigned)s.size() * 0 + 42; }'), 'swapped', 'lambda'), (a(HELD % '[p] { return p; }'), 'swapped', 'lambda'),
            (a('#define N 1\n' + HELD % '[p, s] { return p * N; }'), 'needs-build', None)])
# The same lambda, but what's made from it is laid out another way.
case('template-of-lambda-field', a(ERASED + 'void Print() { int r = 1; if (!first) first = Make([r] { return r + 1; }); printf("%d\\n", first->Run()); }'),
     a(ERASED.replace('F f; TaskOf(F g) : f(g) {}', 'long pad = 0; F f; TaskOf(F g) : f(g) {}') + 'void Print() { int r = 1; if (!first) first = Make([r] { return r + 1; }); printf("%d\\n", first->Run()); }'), 'needs-build')
case('lambda-namespace-scope', a('static auto f = [](int x) { return x + 1; };\nvoid Print() { printf("%d\\n", f(3)); }'),
     a('static auto f = [](int x) { return x + 2; };\nvoid Print() { printf("%d\\n", f(3)); }'), 'needs-build: declaration outside')

# ---- Preprocessor lines, constants, variables, signatures.
case('macro', a('#define SIZE 3\nint F() { return SIZE; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('#define SIZE 4\nint F() { return SIZE; }\nvoid Print() { printf("%d\\n", F()); }'), 'needs-build: preprocessor line')
case('include-added', a('void Print() { printf("%d\\n", 1); }'), a('#include <cstring>\nvoid Print() { printf("%d\\n", (int)strlen("four")); }'), 'needs-build: preprocessor line')
case('constexpr', a('constexpr int K = 3;\nint F() { return K; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('constexpr int K = 4;\nint F() { return K; }\nvoid Print() { printf("%d\\n", F()); }'), 'needs-build: declaration outside')
case('const-table', a('static const int T[3] = {1, 2, 3};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d\\n", F(1)); }'),
     a('static const int T[3] = {1, 9, 3};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d\\n", F(1)); }'), 'needs-build: declaration outside')
case('const-table-longer', a('static const int T[] = {1, 2, 3};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d %d\\n", F(1), (int)sizeof T); }'),
     a('static const int T[] = {1, 9, 3, 4};\nint F(int i) { return T[i]; }\nvoid Print() { printf("%d %d\\n", F(3), (int)sizeof T); }'), 'needs-build: declaration outside')
case('static-signature', a('static int F(int a) { return a; }\nvoid Print() { printf("%d\\n", F(1)); }'),
     a('static int F(int a, int b) { return a + b; }\nvoid Print() { printf("%d\\n", F(1, 5)); }'), 'needs-build: signature')
case('new-global', a('void Print() { printf("%d\\n", 1); }'), a('static int hidden = 42;\nvoid Print() { printf("%d\\n", hidden); }'), 'needs-build: declaration outside')
case('new-global-constructed', a('int Make() { return 6; }\nvoid Print() { printf("%d\\n", 1); }'),
     a('int Make() { return 6; }\nstruct P { int v; P() : v(Make() * 7) {} };\nstatic P p;\nvoid Print() { printf("%d\\n", p.v); }'), 'needs-build: declaration outside')
DYNAMIC = 'int Make() { return 6; }\nstruct P { int v; P(int x) : v(x) {} };\n'
case('constructed-moved', a(DYNAMIC + 'static P p =\n  Make();\nint k = 1;\nvoid Print() { printf("%d\\n", p.v + k); }'),
     a('\n\n' + DYNAMIC + 'static P p =\n  Make();\nint k = 1;\nint Two() { return 2; }\n#define N 3\nvoid Print() { printf("%d\\n", p.v + k + Two() * N); }'), 'needs-build: preprocessor line')
case('constructed-changed', a(DYNAMIC + 'static P p = Make();\nvoid Print() { printf("%d\\n", p.v); }'),
     a(DYNAMIC + 'static P p = Make() + 1;\nvoid Print() { printf("%d\\n", p.v); }'), 'needs-build: p')
case('new-globals-order', a('int Make(int n) { static int all = 1; return all = all * 10 + n; }\nvoid Print() { printf("%d\\n", 1); }'),
     a('int Make(int n) { static int all = 1; return all = all * 10 + n; }\nint first = Make(1), second = Make(2);\nstatic int third =\n  Make(3);\nvoid Print() { printf("%d %d %d\\n", first, second, third); }'), 'needs-build: declaration outside')
case('header-inline-variable', {'a.hpp': '#pragma once\nvoid Print();\nint B();\n', **a('void Print() { printf("%d\\n", B()); }'), 'b.cpp': '#include "a.hpp"\nint B() { return 1; }\n'},
     {'a.hpp': '#pragma once\nvoid Print();\nint B();\ninline int Seed() { static int n = 40; return ++n; }\ninline int shared = Seed();\n',
      **a('void Print() { shared++; printf("%d\\n", B()); }'), 'b.cpp': '#include "a.hpp"\nint B() { return shared; }\n'}, 'needs-build: included by other files')
ALWAYS = '#define FORCE __attribute__((always_inline))\nFORCE int In(int x) { return x + %d; }\n%sint F(int x) { return In(x); }\nint G(int x) { return F(x); }\nvoid Print() { printf("%%d\\n", G(1)); }'
case('always-inline', a(ALWAYS % (1, '')), a(ALWAYS % (2, '')), 'needs-build: always inlined')
case('flatten', a(ALWAYS.replace('FORCE int In', 'int In') % (1, '__attribute__((flatten)) ')), a(ALWAYS.replace('FORCE int In', 'int In') % (2, '__attribute__((flatten)) ')), 'needs-build: flatten')
INLINED = '%sint F(int x) { return x + %d; }\nint G(int x) { %s return F(x); }\nvoid Print() { printf("%%d\\n", G(1)); }'
case('flatten-macro-header', {'a.hpp': '#pragma once\nvoid Print();\n#define HOT __attribute__((flatten))\n', **a(ALWAYS.replace('FORCE int In', 'int In') % (1, 'HOT '))}, a(ALWAYS.replace('FORCE int In', 'int In') % (2, 'HOT ')), 'needs-build: flatten')
case('flatten-header', {'a.hpp': '#pragma once\nvoid Print();\nint F(int x);\n__attribute__((flatten)) inline int G(int x) { return F(x); }\n', **a('int F(int x) { return x + 1; }\nvoid Print() { printf("%d\\n", G(1)); }')},
     a('int F(int x) { return x + 2; }\nvoid Print() { printf("%d\\n", G(1)); }'), 'needs-build: always_inline')
case('fast-named-flatten', {'a.hpp': '#pragma once\nvoid Print();\nstruct Tree { int flatten() const { return 1; } };\n', **a('int flatten(const Tree &t) { return t.flatten(); }\nvoid Print() { printf("%d\\n", flatten(Tree())); }')},
     a('int flatten(const Tree &t) {\n  return t.flatten() + 1; }\nvoid Print() { printf("%d\\n", flatten(Tree())); }'))
case('fast-line-macros', a('#include <cassert>\n#define CHECK(x) do { if (!(x)) printf("line %d\\n", __LINE__); } while (0)\n#define ID(x) x\nint F() { return 1; }\nint G() { CHECK(F() == 9); assert(F()); return ID(3); }\nvoid Print() { printf("%d %d\\n", F(), G()); }'),
     a('#include <cassert>\n#define CHECK(x) do { if (!(x)) printf("line %d\\n", __LINE__); } while (0)\n#define ID(x) x\nint F() {\n\n  return ID(2); }\nint G() { CHECK(F() == 9); assert(F()); return ID(3); }\nvoid Print() { printf("%d %d\\n", F(), G()); }'))
case('inlined-call', a(INLINED % ('', 1, '[[clang::always_inline]]')), a(INLINED % ('', 2, '[[clang::always_inline]]')), 'needs-build: always_inline')
case('inlined-call-macro', a(INLINED % ('int first;\n#define HOT [[clang::always_inline]]\n', 1, 'HOT')), a(INLINED % ('int first;\n#define HOT [[clang::always_inline]]\n', 2, 'HOT')), 'needs-build: always_inline')
case('inlined-call-header', {'a.hpp': '#pragma once\nvoid Print();\nint F(int x);\ninline int G(int x) { [[clang::always_inline]] return F(x); }\n', **a('int F(int x) { return x + 1; }\nvoid Print() { printf("%d\\n", G(1)); }')},
     a('int F(int x) { return x + 2; }\nvoid Print() { printf("%d\\n", G(1)); }'), 'needs-build: always_inline')
case('vector-initializer', a('#include <vector>\nstruct V { std::vector<unsigned> a, b; V(); };\nV::V() : a{1u}, b({2u, 3u}) { a.push_back(1); }\nvoid Print() { printf("%u\\n", V().a[1]); }'),
     a('#include <vector>\nstruct V { std::vector<unsigned> a, b; V(); };\nV::V() : a{1u}, b({2u, 3u}) { a.push_back(2); }\nvoid Print() { printf("%u\\n", V().a[1]); }'), 'needs-build: declaration outside')
case('vector-whole', a('#include <vector>\n#define N 1\nvoid Print() { std::vector<unsigned> v{5u}; v.push_back(N); printf("%u\\n", v[1]); }'),
     a('#include <vector>\n#define N 2\nvoid Print() { std::vector<unsigned> v{5u}, w(v); w.push_back(N); printf("%u\\n", w[1]); }'), 'needs-build: preprocessor line')
case('static-lambda-captures', a('int F() { static auto l = [a = 1](int x) { return x + a; }; return l(1); }\nvoid Print() { printf("%d\\n", F()); }'),
     a('int F() { static auto l = [a = 1, b = 2, c = 3](int x) { return x + a + b + c; }; return l(1); }\nvoid Print() { printf("%d\\n", F()); }'), None)
HALF = 'int F() { return %d; }\n__attribute__((patchable_function_entry(0))) int G() { return %d; }\nint H() { return %d; }\nvoid Print() { printf("%%d %%d %%d\\n", F(), G(), H()); }'
case('refused-changes-nothing', a(HALF % (1, 2, 3)), a(HALF % (4, 5, 6)), 'needs-build: no patchable entry',
     steps=[(a(HALF % (4, 2, 6)), 'swapped', None)])
case('function-removed', a('static int F() { return 1; }\nint G() { return 2; }\nvoid Print() { printf("%d\\n", F()); }'),
     a('int G() { return 2; }\nvoid Print() { printf("%d\\n", G()); }'), 'needs-build: signature')
case('removed-but-used', {**a('int G() { return 2; }\nvoid Print() { printf("1\\n"); }'), 'b.cpp': 'int G();\nint H() { return G(); }\n'},
     a('void Print() { printf("1\\n"); }'), 'needs-build')
case('enum-value-added', a('enum E { A, B };\nint F(int e) { switch (e) { case A: return 1; case B: return 2; } return 0; }\nvoid Print() { printf("%d\\n", F(B)); }'),
     a('enum E { A, B, C };\nint F(int e) { switch (e) { case A: return 1; case B: return 2; case C: return 3; } return 0; }\nvoid Print() { printf("%d\\n", F(C)); }'), 'needs-build: declaration outside')
# Types that clang writes alike. Nothing about them changed, so it must swap; or the one that isn't looked at first did.
POOL = '#define SAID "%s"\n#define PAGE %d\ntemplate <int SIZE> struct Pool { enum { PER = PAGE / SIZE }; char items[4]; int Per() { return PER; } };\nstatic Pool<120> a;\nstatic Pool<80> b;\nvoid Print() { printf(SAID " %%d %%d\\n", a.Per(), b.Per()); }'
case('unnamed-enum-instantiations', a(POOL % ('one', 4096)), a(POOL % ('two', 4096)), 'needs-build: preprocessor line')
case('unnamed-enum-instantiations-changed', a(POOL % ('one', 4096)), a(POOL % ('one', 8192)), 'needs-build')
POOL_80 = 'template <int SIZE> struct Pool { enum { PER = 4096 / SIZE }; };\ntemplate <> struct Pool<80> { enum { PER = %d }; };\nstatic int per[] = {Pool<120>::PER, Pool<80>::PER};\nvoid Print() { printf("%%d %%d\\n", per[0], Pool<80>::PER); }'
case('unnamed-enum-one-changed', a(POOL_80 % 51), a(POOL_80 % 52), 'needs-build')
case('unnamed-enum-namespaces', a('#define K 1\nnamespace x { enum { N = 1 }; }\nnamespace y { enum { N = 2 }; }\nvoid Print() { printf("%d %d %d\\n", K, x::N, y::N); }'),
     a('#define K 2\nnamespace x { enum { N = 1 }; }\nnamespace y { enum { N = 2 }; }\nvoid Print() { printf("%d %d %d\\n", K, x::N, y::N); }'), 'needs-build: preprocessor line')
case('unnamed-enum-first-added', a('enum { A, B };\nstatic int now = B;\nvoid Print() { printf("%d\\n", now == B); }'),
     a('enum { Z, A, B };\nstatic int now = B;\nvoid Print() { printf("%d\\n", now == B); }'), 'needs-build')
NESTED = '#define K %d\nint F() { struct A { struct N { int x; }; }; struct B { struct N { int x%s; }; }; static A::N a; static B::N b; return (int)(sizeof a + sizeof b) + K; }\nvoid Print() { printf("%%d\\n", F()); }'
case('local-types-alike', a(NESTED % (1, ', y')), a(NESTED % (2, ', y')), 'needs-build: preprocessor line')
case('local-types-alike-changed', a(NESTED % (1, ', y')), a(NESTED % (1, ', y, z')), 'needs-build: ')
# The changed one is now like the other of its name, so comparing it with that one says nothing. What `b` points to is as it was.
HIDDEN = 'int F() { struct A { struct N { int y; }; }; struct B { struct N { int %sy; }; }; static void *a, *b;\n  if (!b) { a = new A::N{7}; B::N *n = new B::N(); n->y = 2; b = n; }\n  return ((A::N *)a)->y * 10 + ((B::N *)b)->y; }\nvoid Print() { printf("%%d\\n", F()); }'
case('local-types-alike-hidden', a(HIDDEN % 'x, '), a(HIDDEN % ''), 'needs-build: ')
BOXES = '#define K %d\ntemplate <class T> struct Box { T value; };\nint F() { struct L { int x; }; static Box<L> b{{1}}; return b.value.x; }\nint G() { struct L { long x, y; }; static Box<L> b{{2, 3}}; return (int)b.value.y; }\nvoid Print() { printf("%%d %%d %%d\\n", K, F(), G()); }'
case('templates-of-local-types', a(BOXES % 1), a(BOXES % 2), 'needs-build: preprocessor line')
UNNAMED = 'struct S { struct { int %s; } *at; S() : at(new __typeof__(*at){1, 2}) {} };\nstatic S s;\nvoid Print() { printf("%%d\\n", s.at->a * 10 + s.at->b); }'
case('unnamed-struct-same-size', a(UNNAMED % 'a, b'), a(UNNAMED % 'b, a'), 'needs-build')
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
case('macro-function-edited', a(TESTS % (ONE % 1 + TWO % 2)), a(TESTS % (ONE % 3 + TWO % 2)), steps=[(a(TESTS % (ONE % 3 + TWO % 4)), 'swapped', None)])
case('macro-function-added', a(TESTS % (ONE % 1)), a(TESTS % (ONE % 1 + TWO % 2)),
     steps=[(a(TESTS % (ONE % 5 + TWO % 2)), 'swapped', None), (a(TESTS % (ONE % 5 + TWO % 3)), 'swapped', None), (a('#define K 1\n' + TESTS % (ONE % 6 + TWO % 3)), 'needs-build', None)])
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
     steps=[(a('void Print() { printf("%d!\\n", Get()); }'), 'swapped', None), ({'a.hpp': NOTED % ('// about\n', '', 4)}, 'needs-build', None)])
case('header-comment-line', {'a.hpp': NOTED % ('', '', '__LINE__'), **a('void Print() { printf("%d\\n", Get()); }')}, {'a.hpp': NOTED % ('// about\n// it\n', '', '__LINE__')}, 'needs-build: included by other files')
case('header-comment-assert', {'a.hpp': NOTED % ('', 'static int one = 1; assert(one); ', 3), **a('void Print() { printf("%d\\n", Get()); }')}, {'a.hpp': NOTED % ('// about\n// it\n', 'static int one = 1; assert(one); ', 3)}, 'needs-build: included by other files')
AHEAD = '#define K %d\nstatic int twice(int x) { return x * 2; }\nint F() { static int calls = 10; return ++calls; }\nvoid Print() { auto add = [](int x) { return x + %d; }; printf("#%%d\\n", F()); printf("%%d %%d\\n", twice(K), add(1)); }'
case('prepared-while-idle', a(AHEAD % (1, 1)), a(AHEAD % (1, 2)),
     steps=[({None: 3, **a(AHEAD % (2, 2))}, 'needs-build', None), ({None: 3, **a(AHEAD % (2, 3))}, 'needs-build', None), ({None: 1.2, **a(AHEAD % (3, 4))}, 'needs-build', None)])
# A function that never returns goes on with its old code, and the user is told.
LOOPS = '#include <thread>\n#include <unistd.h>\nstatic void Loop() { for (;;) usleep(%d); }\nvoid Print() { static bool once = [] { std::thread(Loop).detach(); return true; }(); usleep(20000); printf("%%d\\n", once); }'
case('running-function', a(LOOPS % 1000), a(LOOPS % 2000), note='seems to be running')
case('initial-value-untouched', a('int limit = 5;\nvoid Print() { printf("%d\\n", limit); }'), a('int limit = 6;\nvoid Print() { printf("%d\\n", limit); }'), 'needs-build: declaration outside')
case('initial-value-used', a('int limit = 5;\nvoid Print() { limit++; printf("#%d\\n", 1); }'), a('int limit = 9;\nvoid Print() { limit++; printf("#%d\\n", 1); }'),
     'needs-build')
case('field-added', a('struct S { int a = 1; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a); }'),
     a('struct S { int a = 1; int b = 2; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a + s.b); }'), 'needs-build')
case('virtual-added', a('struct S { virtual int F() { return 1; } };\nstatic S s;\nvoid Print() { S *p = &s; printf("%d\\n", p->F()); }'),
     a('struct S { virtual int G() { return 3; } virtual int F() { return 1; } };\nstatic S s;\nvoid Print() { S *p = &s; printf("%d\\n", p->F()); }'), 'needs-build')
TLS = 'static int Init() { return 7; }\n%sthread_local int t = Init();\nint Other() { return t; }\nint F() { return t + %d; }\nvoid Print() { printf("%%d %%d\\n", F(), Other()); }'
case('thread-local-dynamic', a(TLS % ('', 1)), a(TLS % ('', 2)))
case('thread-local-dynamic-static', a(TLS % ('static ', 1)), a(TLS % ('static ', 2)),
     steps=[(a('#define N 5\n' + (TLS % ('static ', 2)).replace('t + 2', 't + N')), 'needs-build', None)])
FIRST = 'static int Init() { return 7; }\n%sthread_local int t = Init();\nint F() { return %s; }\nvoid Print() { printf("%%d\\n", F()); }'
case('thread-local-first-use', a(FIRST % ('', '1')), a(FIRST % ('', 't')))
case('thread-local-first-use-static', a(FIRST % ('static ', '1')), a(FIRST % ('static ', 't')), 'needs-build: thread_local variable is used for the first time')
case('thread-local-changed', a('thread_local int t = 1;\nvoid Print() { printf("%d\\n", t); }'), a('thread_local int t = 2;\nvoid Print() { printf("%d\\n", t); }'), 'needs-build: ')
case('enum-renumbered', a('enum E { A, B };\nstatic E e = B;\nvoid Print() { printf("%d\\n", e); }'), a('enum E { N, A, B };\nstatic E e = B;\nvoid Print() { printf("%d\\n", e); }'), 'needs-build: ')
case('main', {**a('void Print() { printf("1\\n"); }')}, {'main.cpp': MAIN.replace('puts(".")', 'puts(",")')}, 'needs-build: main')
case('field-then-body', a('struct S { int a = 1; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a); }'),
     a('struct S { int a = 1; int b = 2; };\nstatic S s;\nvoid Print() { printf("%d\\n", s.a + s.b); }'), 'needs-build',
     steps=[(a('struct S { int a = 1; int b = 2; };\nstatic S s;\nvoid Print() { printf("%d!\\n", s.a + s.b); }'), 'needs-build: declaration outside', None),
            (a('struct S { int a = 1; };\nstatic S s;\nvoid Print() { printf("%d!\\n", s.a); }'), 'swapped', None)])

# ---- Headers and several files.
H = '#pragma once\nvoid Print();\n'
TWO = {'b.cpp': '#include "a.hpp"\nint B() { return Inline() * 10; }\n'}
case('header-inline', {'a.hpp': H + 'inline int Inline() { return 1; }\nint B();\n', **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO},
     {'a.hpp': H + 'inline int Inline() { return 2; }\nint B();\n'}, 'needs-build: included by other files')
case('header-constant', {'a.hpp': H + 'constexpr int K = 1;\ninline int Inline() { return K; }\nint B();\n', **a('void Print() { printf("%d %d\\n", K, B()); }'), **TWO},
     {'a.hpp': H + 'constexpr int K = 7;\ninline int Inline() { return K; }\nint B();\n'}, 'needs-build: included by other files')
case('header-field', {'a.hpp': H + 'struct S { int a = 1; };\ninline int Inline() { return 1; }\nint B();\n', **a('static S s;\nvoid Print() { printf("%d\\n", s.a); }'), **TWO},
     {'a.hpp': H + 'struct S { int z = 4; int a = 1; };\ninline int Inline() { return 1; }\nint B();\n'}, 'needs-build')
case('header-comment', {'a.hpp': H, **a('void Print() { printf("1\\n"); }')}, {'a.hpp': H + '// more\n'}, 'unchanged')
HI = lambda n: {'a.hpp': H + f'inline int Inline() {{ return {n}; }}\nint B();\n'}
case('header-no-deps', {**HI(1), **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO}, HI(2), 'needs-build: included by other files', deps=False,
     steps=[(a('void Print() { printf("%d %d!\\n", Inline(), B()); }'), 'needs-build', None), (HI(3), 'needs-build', None)])
case('header-no-deps-with-body', {**HI(1), **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO}, {**HI(2), **a('void Print() { printf("%d %d!\\n", Inline(), B()); }')}, 'needs-build: included by other files', deps=False)
case('lambda-outside-after-body', a('static auto f = [](int x) { return x + 1; };\nint G() { return 1; }\nstatic auto h = [](int x) { return x * 9; };\nvoid Print() { printf("%d %d %d\\n", f(3), G(), h(2)); }'),
     a('static auto f = [](int x) { return x + 1; };\nint G() { auto k = [] { return 4; }; return k(); }\nstatic auto h = [](int x) { return x * 9; };\nvoid Print() { printf("%d %d %d\\n", f(3), G(), h(2)); }'),
     steps=[(a('static auto f = [](int x) { return x + 2; };\nint G() { auto k = [] { return 4; }; return k(); }\nstatic auto h = [](int x) { return x * 8; };\nvoid Print() { printf("%d %d %d\\n", f(3), G(), h(2)); }'), 'needs-build', None)])
# One file that includes the others: Redactor is built like this.
UNITY = {'show.cpp': '', 'unity.cpp': '#include "one.inc.cpp"\n#include "two.inc.cpp"\n#include "three.inc.cpp"\n', 'one.inc.cpp': SHOW + 'static int One() { return 1; }\n',
         'two.inc.cpp': '#include "a.hpp"\nstruct Two { int v = 2; int Get() { return v; } };\nstatic Two two;\nint TwoF() { return two.Get() + One(); }\n',
         'three.inc.cpp': '#include <cstdio>\nvoid Print() { printf("%d %d\\n", One(), TwoF()); }\n'}
def unity(name, old, new, **more):
  text = UNITY[name]
  assert old in text
  return {name: text.replace(old, new)}
case('unity-first', UNITY, unity('one.inc.cpp', 'return 1;', 'return 5;'), units=['main.cpp', 'unity.cpp'],
     steps=[(unity('two.inc.cpp', '+ One()', '* One()'), 'swapped', None), (unity('three.inc.cpp', '%d %d', '%d, %d'), 'swapped', None)])
case('unity-inline', UNITY, unity('two.inc.cpp', 'return v;', 'return v * 10;'), 'needs-build: declaration outside', units=['main.cpp', 'unity.cpp'],
     steps=[(unity('three.inc.cpp', '%d %d', '%d, %d'), 'needs-build', None), (unity('one.inc.cpp', 'return 1;', 'return 5;'), 'needs-build', None)])
case('unity-new-function-used-later', UNITY, unity('one.inc.cpp', 'static int One()', 'int Zero() { return 100; }\nstatic int One()'), units=['main.cpp', 'unity.cpp'],
     steps=[(unity('three.inc.cpp', 'One(), TwoF()', 'Zero(), TwoF()'), 'swapped', None)])
case('unity-two-files', UNITY, {**unity('one.inc.cpp', 'return 1;', 'return 5;'), **unity('three.inc.cpp', '%d %d', '%d, %d')}, units=['main.cpp', 'unity.cpp'])
case('unity-header', UNITY, {'a.hpp': '#pragma once\nvoid Print();\ninline int Extra() { return 9; }\n', **unity('two.inc.cpp', '+ One()', '* Extra()')}, 'needs-build: included by other files', units=['main.cpp', 'unity.cpp'])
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
case('unity-nested', NESTED, nested('leaf.inc.cpp', 'return 1;', 'return 5;'), **NESTED_AS,
     steps=[(nested('bare.inc.cpp', '10', '20'), 'swapped', None), (nested('group.inc.cpp', '+ Bare', '* Bare'), 'swapped', None),
            (nested('dir/sub/last.inc.cpp', '%d %d', '%d, %d'), 'swapped', None), (nested('unity.cpp', 'return 7', 'return 8'), 'swapped', None),
            (nested('never.inc.cpp', '11', '12'), 'unchanged', None)])
case('unity-nested-whole', NESTED, nested('leaf.inc.cpp', 'static int leaf_calls;', 'static int leaf_calls, more = 3;') | nested('unity.cpp', 'return 7', 'return 8'), 'needs-build: declaration outside', **NESTED_AS,
     steps=[(nested('bare.inc.cpp', 'static int Bare() { return 10; }', 'static int ten = 30;\nstatic int Bare() { return ten; }'), 'needs-build', None),
            (nested('group.inc.cpp', '+ Bare()', '* Bare()'), 'needs-build', None), (nested('unity.cpp', 'return 7', 'return 9'), 'needs-build', None),
            (nested('bare.inc.cpp', 'static int Bare() { return 10; }', 'static int ten = 30, two = 2;\nstatic int Bare() { return ten * two; }'), 'needs-build', None)])
case('unity-part-named-twice', {**NESTED, 'unity.cpp': '#include "leaf.inc.cpp"\n' + NESTED['unity.cpp']}, nested('leaf.inc.cpp', 'return 1;', 'return 5;'), **NESTED_AS)
case('unity-part-twice', {**UNITY, 'unity.cpp': '#define NAME First\n#include "each.inc.cpp"\n#undef NAME\n#define NAME Second\n#include "each.inc.cpp"\n#undef NAME\n' + UNITY['unity.cpp'],
      'each.inc.cpp': 'static int NAME() { return __LINE__ * 2; }\n', 'three.inc.cpp': '#include <cstdio>\nvoid Print() { printf("%d %d\\n", First(), Second()); }\n'},
     {'each.inc.cpp': 'static int NAME() { return __LINE__ * 3; }\n'}, 'needs-build: more than one place', units=['main.cpp', 'unity.cpp'])
# Functions whose type their body says: read only if something wanted uses them, by whatever way.
DEDUCED = '#include <functional>\nstatic auto Unused(int x)\n{\n  std::function<int(int)> f = [](int y) { return y; };\n  return f(x);\n}\nstatic auto Base() { return 2.5; }\nstatic auto Next() { return Base() * 2; }\n#define NEXT Next()\nstatic auto &Kept() { static int kept = 40; return ++kept; }\n' \
          'static int By(int x) { return x + (int)NEXT; }\nvoid Print() { printf("%d %d %d\\n", By(1), Unused(3), (int)Fetch(Tag()) + By(0)); printf("#%d\\n", Kept()); }'
DEDUCED_H = {'a.hpp': '#pragma once\nvoid Print();\nstruct Tag {};\ntemplate <class T> long Get(T, ...) { return 1; }\ntemplate <class T> long Fetch(T t) { return Get(t); }\n'}
case('deduced-types', {**DEDUCED_H, **a(DEDUCED)}, a(DEDUCED.replace('return x + (int)', 'return x * 7 + (int)')),
     steps=[(a(DEDUCED.replace('Print() { ', 'Print() {\n  printf("more\\n"); ')), 'swapped', None),
            (a(DEDUCED.replace('Base() { return 2.5; }', 'Base() { return 7; }')), 'needs-build', None),
            (a(DEDUCED.replace('Base() { return 2.5; }', 'Base() { return 7; }').replace('return x + (int)', 'return x * 5 + (int)')), 'needs-build', None)])
case('deduced-type-found-by-argument', {**DEDUCED_H, **a('static auto Get(Tag) { return 20l; }\nvoid Print() { printf("%ld\\n", Fetch(Tag())); }')},
     a('static auto Get(Tag) { return 20l; }\nvoid Print() { printf("%ld!\\n", Fetch(Tag())); }'))
# mold puts all of an object's symbols under its file's name, not only the static ones; both have a Helper().
case('same-file-name', {**a('int X();\nint Y();\nvoid Print() { printf("%d %d\\n", X(), Y()); }'), 'x/part.cpp': 'static int Helper() { return 100; }\nint X() { return Helper(); }\n',
      'y/part.cpp': 'static int Helper() { return 1; }\nint Y1() { return 1; }\nint Y2() { return 2; }\nint Y3() { return 3; }\nint Y4() { return 4; }\nint Y() { return Helper() + Y1(); }\n'},
     {'y/part.cpp': 'static int Helper() { return 1; }\nint Y1() { return 1; }\nint Y2() { return 2; }\nint Y3() { return 3; }\nint Y4() { return 4; }\nint Y() { return Helper() + Y2(); }\n'},
     units=['main.cpp', 'show.cpp', 'a.cpp', 'x/part.cpp', 'y/part.cpp'], flags=['-fuse-ld=mold'],
     steps=[({'x/part.cpp': 'static int Helper() { return 200; }\nint X() { return Helper(); }\n'}, 'swapped', None)])
case('type-after-parameters', a('struct T { int v = 1; auto Get() const -> int; };\nauto T::Get() const -> int { return v; }\nstatic auto Twice(int x) -> int { return x * 2; }\nauto Unused() -> const char * { return "a"; }\nvoid Print() { printf("%d %d\\n", T().Get(), Twice(4)); }'),
     a('struct T { int v = 1; auto Get() const -> int; };\nauto T::Get() const -> int { return v + 5; }\nstatic auto Twice(int x) -> int { return x * 3; }\nauto Unused() -> const char * { return "a"; }\nvoid Print() { printf("%d %d\\n", T().Get(), Twice(4)); }'),
     steps=[(a('struct T { int v = 1; auto Get() const -> int; };\nauto T::Get() const -> int { return v + 5; }\nstatic auto Twice(int x) -> long { return x * 3 + (1l << 40); }\nauto Unused() -> const char * { return "a"; }\nvoid Print() { printf("%d %ld\\n", T().Get(), Twice(4)); }'), 'needs-build', None)])
case('assert-below-type-after-parameters', a('#include <cassert>\nint F(int x) { return x; }\nauto G(int x) -> int { assert(x); return x; }\nvoid Print() { printf("%d %d\\n", F(1), G(2)); }'),
     a('#include <cassert>\nint F(int x) {\n  return x + 1; }\nauto G(int x) -> int { assert(x); return x; }\nvoid Print() { printf("%d %d\\n", F(1), G(2)); }'))
case('source-in-two-units', {**a('#include "part.cpp"\nint B();\nvoid Print() { printf("%d %d\\n", Part(), B()); }'), 'b.cpp': '#include "part.cpp"\nint B() { return Part() * 2; }\n', 'part.cpp': 'static int Part() { return 1; }\n'},
     {'part.cpp': 'static int Part() { return 5; }\n'}, 'needs-build: more than one place')
case('signature-across-files', {'a.hpp': H + 'int Sum(int);\n', **a('void Print() { printf("%d\\n", Sum(1)); }'), 'b.cpp': '#include "a.hpp"\nint Sum(int a) { return a; }\n'},
     {'a.hpp': H + 'int Sum(int, int);\n', **a('void Print() { printf("%d\\n", Sum(1, 4)); }'), 'b.cpp': '#include "a.hpp"\nint Sum(int a, int b) { return a + b; }\n'}, 'needs-build')
case('header-then-body', {'a.hpp': H + 'inline int Inline() { return 1; }\nint B();\n', **a('void Print() { printf("%d %d\\n", Inline(), B()); }'), **TWO},
     {'a.hpp': H + 'inline int Inline() { return 2; }\nint B();\n'}, 'needs-build: included by other files',
     steps=[(a('void Print() { printf("%d %d!\\n", Inline(), B()); }'), 'needs-build', None),
            ({'a.hpp': H + 'inline int Inline() { return 3; }\nint B();\n'}, 'needs-build', None)])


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
  def __init__(self, options, dir, exe, warm, build):
    self.events, self.pending, self.answers = [], b'', b''
    fifo = os.path.join(dir, 'answers')
    os.mkfifo(fifo)
    self.fifo = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)
    self.stderr = open(os.path.join(dir, 'stderr'), 'w')
    self.process = subprocess.Popen([options.live, '-p', os.path.dirname(exe), '-s', os.path.join(dir, 'src'), *(['--build', build] if build else ['--no-build']), '--json',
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


def play(options, name, files, steps, std, flags, deps, units, build):
  dir = os.path.join(options.work, name)
  shutil.rmtree(dir, ignore_errors=True)
  write(dir, files)
  exe = compile_all(dir, files, std, flags, os.path.join(dir, 'obj'), deps, units)
  command = ''
  if build:
    link = json.load(open(os.path.join(dir, 'obj/compile_commands.json')))
    command = (build if isinstance(build, str) else '') + ' && '.join([shlex.join(c['arguments']) for c in link] + [shlex.join([CXX, *(c['output'] for c in link), '-o', exe + '.new']), shlex.join(['mv', exe + '.new', exe])])
  live = Live(options, dir, exe, units[-1] if units else 'a.cpp', command)
  seen = []
  try:
    calls = 1
    shown = live.show()
    if state(shown)[:1] != ['#1']: raise Failed('the first answer is odd: ' + shown)
    for number, (after, want, note) in enumerate(steps):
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
      while build and event['event'] in ('needs-build', 'building'): event = live.event(60)
      said = event['event'] + (': ' + event.get('detail', '') if event.get('detail') else '')
      seen.append(f"{(said or 'no answer').splitlines()[0]} ({event.get('ms', 0) - event.get('waitMs', 0):.0f} ms)" + ''.join(' note: ' + n for n in event.get('notes', [])))
      if want is None:
        if event['event'] not in ('swapped', 'needs-build'): raise Failed('expected swapped or needs-build')
      else:
        kind, _, reason = want.partition(': ')
        if event['event'] != kind or reason not in said: raise Failed(f'expected {want}')
      if note and not any(note in n for n in event.get('notes', [])): raise Failed('no note about: ' + note)

      calls = 1 if event['event'] == 'restarted' else calls + 1
      before, shown = shown, live.show()
      if f'#{calls}' not in state(shown): raise Failed(f'state was lost: call {calls} says {state(shown)}')
      if event['event'] in ('swapped', 'unchanged', 'restarted'):
        clean = compile_all(dir, files, std, flags, os.path.join(dir, f'clean{number}'), units=units)
        expected = subprocess.run([clean], input='r\n', capture_output=True, text=True, timeout=10).stdout[:-2]
        if plain(shown) != plain(expected): raise Failed(f'the program prints {plain(shown)}, a clean build {plain(expected)}')
        moved = [line for line in state(shown) if line in state(expected)]
        if moved and event['event'] != 'restarted': raise Failed(f'state started again: {moved}')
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
  p.add_argument('--keep', action='store_true')
  p.add_argument('-v', action='store_true')
  options = p.parse_args()
  failures, ran, start = 0, 0, time.monotonic()
  for name, files, steps, std, flags, deps, units, build in CASES:
    if not re.search(options.only, name): continue
    ran += 1
    try:
      # The note that a function is running is a hint: it's left out if its thread was busy at that moment.
      for _ in range(3):
        why, seen = play(options, name, files, steps, std, flags, deps, units, build)
        if not str(why).startswith('no note about: seems to be running'): break
    except Failed as failed: why, seen = str(failed), []
    failures += why is not None
    if why or options.v:
      print(('FAIL ' if why else 'ok   ') + name + (': ' + why if why else ''), flush=True)
      for line in seen: print('       ' + line[:260], flush=True)
  print(f'{ran - failures} of {ran} passed in {time.monotonic() - start:.0f} s')
  return 1 if failures or not ran else 0


if __name__ == '__main__': sys.exit(main())
