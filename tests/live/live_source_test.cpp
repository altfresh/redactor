// The live engine's reading of source files: which edits it may take for a change
// of function bodies only. Calling anything else one is how a program silently ends
// up running code no clean build would have, so most of this is about refusing.

#include "Live/LiveCompare.hpp"
#include "Live/LiveSource.hpp"

#include <cstdio>
#include <string>

static int failures = 0;

static std::string Verdict(const std::string &before, const std::string &after)
{
  SourceMap a = MapSource(before), b = MapSource(after);
  SourceChange change = CompareSources(a, before, b, after);
  if (!change.other.empty()) return "build";
  std::string names;
  for (UZ i : change.functions) names += (names.empty() ? "" : " ") + b.chunks[i].name;
  for (auto [was, i] : change.moved) names += (names.empty() ? "moved " : " moved ") + (b.chunks[i].name.empty() ? "?" : b.chunks[i].name);
  return names;
}

static void Expect(const char *what, const std::string &before, const std::string &after, const std::string &expected)
{
  std::string got = Verdict(before, after);
  if (got == expected) return;
  printf("FAIL %s: expected \"%s\", got \"%s\"\n", what, expected.c_str(), got.c_str());
  failures++;
}

int main()
{
  const std::string f = "#include <x>\nint g;\nint F(int a) { return a; }\n";
  Expect("a body", f, "#include <x>\nint g;\nint F(int a) { return a + 1; }\n", "F");
  Expect("a comment", f, "#include <x>\nint g; // hm\nint F(int a) { return /* */ a; }\n", "moved F");
  Expect("two bodies", "void A() { a; } void B::C() const { b; }", "void A() { c; } void B::C() const { d; }", "A B::C");
  Expect("in a namespace", "namespace N { namespace { int F() { return 1; } } }", "namespace N { namespace { int F() { return 2; } } }", "F");
  Expect("a destructor", "A::~A() { x; }", "A::~A() { y; }", "A::~A");
  Expect("an initializer list", "A::A() : a(1), b{2} { x; }", "A::A() : a(1), b{2} { y; }", "A::A");
  Expect("a template return type", "std::vector<int> F(std::map<int, int> m) { a; }", "std::vector<int> F(std::map<int, int> m) { b; }", "F");
  Expect("a brace default", "int F(X x = {}) { a; }", "int F(X x = {}) { b; }", "F");
  Expect("braces in strings", "int F() { return '{' + \"}\"[0]; }", "int F() { return '}' + \"{\"[0]; }", "F");
  Expect("a raw string", "int F() { f(R\"x(})\" })x\"); }", "int F() { f(R\"x(})\" {)x\"); }", "F");
  Expect("a new function", "int F() { return 1; }", "static int Fresh() { return 2; }\nint F() { return Fresh(); }", "Fresh F");
  Expect("digit separators", "int F() { return 1'000; } int G() { return 1; }", "int F() { return 2'000; } int G() { return 1; }", "F");
  for (const char *op : {"operator=", "operator==", "operator<", "operator<<", "operator>=", "operator()", "operator[]", "operator->", "operator bool", "operator std::vector<int>"}) {
    std::string start = std::string("A A::") + op + "(const A &o) { return o; }\nint F(int x) { return ";
    Expect("below an operator", start + "1; }\nint G() { return 1; }", start + "2; }\nint G() { return 1; }", "F");
    Expect("an operator", start + "1; }", "A A::" + (op + std::string("(const A &o) { return x; }\nint F(int x) { return 1; }")), std::string("A::") + op);
  }
  Expect("below a function that returns a struct", "struct stat S(int a) { return a; }\nint F() { return 1; }\nint x;",
         "struct stat S(int a) { return a; }\nint F() { return 2; }\nint x;", "F");
  Expect("a packed struct", "struct __attribute__((packed)) { int a; } s;\nint F() { return 1; }",
         "struct __attribute__((packed)) { long a; } s;\nint F() { return 1; }", "build");
  Expect("a function try block", "struct T { int v; T(int x); };\nT::T(int x) try : v(x) { throw 1; } catch (int c) { v = c; } catch (...) { v = 2; }\nint G() { return 1; }",
         "struct T { int v; T(int x); };\nT::T(int x) try : v(x) { throw 1; } catch (int c) { v = c; } catch (...) { v = 3; }\nint G() { return 1; }", "T::T");
  Expect("a function try block without members", "int F() try { return 1; } catch (...) { return 2; }\nint G() { return 1; }", "int F() try { return 1; } catch (...) { return 3; }\nint G() { return 1; }", "F");
  Expect("a byte order mark", "\xef\xbb\xbf#include <a>\nint F() { return 1; }", "\xef\xbb\xbf#include <a>\nint F() { return 2; }", "F");
  if (MapSource("\xef\xbb\xbf#include <a>\nint x;").preamble_end != 16 || MapSource("\xef\xbb\xbfint x;").preamble_end != 3) { printf("FAIL preamble after a byte order mark\n"); failures++; }
  Expect("a brace in both branches", "int F(int x) {\n#if 1\n if (x) {\n#else\n if (!x) {\n#endif\n return 1; } return 2; }", "int F(int x) {\n#if 1\n if (x) {\n#else\n if (!x) {\n#endif\n return 3; } return 2; }", "F");
  Expect("branches with different braces", "int F(int x) {\n#if 1\n if (x) {\n#else\n {{\n#endif\n return 1; } return 2; }", "int F(int x) {\n#if 1\n if (x) {\n#else\n {{\n#endif\n return 3; } return 2; }", "build");
  for (const char *head : {"auto F(int a) -> int", "static auto F() -> std::vector<int>", "auto A::F() const noexcept -> decltype(x)", "static\nauto F(X x = {}) -> const T *", "auto A::operator->() -> T *", "[[nodiscard]] auto F() -> struct S"}) {
    std::string start = head, name = start.find("->()") != start.npos ? "A::operator->" : start.find("A::") != start.npos ? "A::F" : "F";
    Expect(head, start + " { return 1; }\nint G() { return 1; }", start + " { return 2; }\nint G() { return 1; }", name);
    Expect("below a type said after the parameters", start + " { return 1; }\nint G() { return 1; }", start + " { return 1; }\nint G() { return 2; }", "G");
  }
  Expect("a type said after the parameters changed", "auto F() -> int { return 1; }", "auto F() -> long { return 1; }", "build");
  for (const char *head : {"auto F() -> auto", "auto F() -> decltype(auto)", "auto F(auto x) -> int", "int F(auto x)", "auto F(int x) -> int requires true", "inline auto F() -> int", "auto f = [](int) -> int", "template <class T> auto F(T t) -> int", "constexpr auto F() -> int"}) {
    std::string start = head, end = start.find('=') != start.npos ? "};" : "}";
    Expect(head, start + " { return 1; " + end, start + " { return 2; " + end, "build");
    Expect("below it", start + " { return 1; " + end + "\nint G() { return 1; }", start + " { return 1; " + end + "\nint G() { return 2; }", "G");
  }
  Expect("below a template with classes", "template <class T> auto F(T t) -> std::vector<T> { return 1; }\nint G() { return 1; }\nint x;", "template <class T> auto F(T t) -> std::vector<T> { return 1; }\nint G() { return 2; }\nint x;", "G");
  // Macros around functions: the body is what changed, whatever they stand for.
  auto body = [&](const char *what, std::string text, const char *name) {
    std::string before = text, after = text;
    before.replace(before.find("BODY"), 4, "return 1;");
    after.replace(after.find("BODY"), 4, "return 2;");
    Expect(what, before, after, name);
  };
  body("a macro for a prefix", "API int F(int a) { BODY }\nint G() { return 1; }", "F");
  body("a macro with arguments before", "NOTE(\"x\")\nint F(int a) { BODY }", "F");
  body("a macro with the return type", "API(int) F(int a) { BODY }", "F");
  body("a macro before a constructor", "NOTE(1) A::A(int a) : x(a) { BODY }", "A::A");
  body("a macro after", "int F() NOTHROW { BODY }", "F");
  body("a macro with arguments after", "int F() CHECKED(1) { BODY }", "F");
  body("a macro after const", "int A::F() const NOTHROW { BODY }", "A::F");
  body("a macro for attributes", "__attribute__((noinline)) int F() { BODY }", "F");
  body("attributes", "[[nodiscard]] int F() { BODY }", "F");
  body("a macro that opens a namespace", "NS_BEGIN\nint F() { BODY }\nNS_END\nint G() { return 1; }", "F");
  body("a macro before a namespace", "NS_BEGIN\nnamespace a {\nint F() { BODY }\n}\nNS_END", "F");
  body("a macro, then an #if", "NS_BEGIN\n#ifdef X\nint H() { return 1; }\n#endif\nint F() { BODY }\nNS_END", "F");
  body("a namespace with a macro", "namespace a EXPORTED { namespace b::c { int F() { BODY } } }", "F");
  body("in an #if", "#if A\nint F() { BODY }\n#else\nint F() { return 3; }\n#endif", "F");
  body("two heads", "#if A\nint F(int a)\n#else\nint F(long a)\n#endif\n{ BODY }\nint G() { return 1; }", "F");
  body("an #if in the body", "int F() {\n#if A\n if (x) { BODY }\n#endif\n return 0; }", "F");
  if (MapSource("#if A\nint F() { }\n#endif").chunks[1].conditional_depth != 1) { printf("FAIL conditional depth\n"); failures++; }
  Expect("moved down", "int F() { return 1; }\nint G() { return 2; }", "int F() {\n return 1; }\n\nint G() { return 2; }", "moved F moved G");
  Expect("a function removed", "int F(int a) { return 1; }\nint F(long a) { return 2; }\nint G() { return F(1); }", "int F(long a) { return 2; }\nint G() { return F(1); }", "build");
  Expect("two swapped", "int F() { return 1; }\nint G() { return 2; }", "int G() { return 2; }\nint F() { return 1; }", "build");
  Expect("moved over a declaration", "int F() { return 1; }\nint x;", "int x;\nint F() { return 1; }", "build");
  Expect("namespaces swapped", "namespace A { int F() { return 1; } } namespace B { int F() { return 2; } }", "namespace B { int F() { return 2; } } namespace A { int F() { return 1; } }", "build");
  Expect("in one of two namespaces", "namespace A { int F() { return 1; } } namespace B { int F() { return 2; } }", "namespace A { int F() { return 1; } } namespace B { int F() { return 3; } }", "F");
  Expect("main", "int main() { return 1; }", "int main() { return 2; }", "build");
  Expect("a define in a body", "int F() {\n#define X 1\n return X; }", "int F() {\n#define X 2\n return X; }", "build");
  Expect("an #if in a body", "int F() {\n#if X\n return 1;\n#endif\n return 2; }", "int F() {\n#if X\n return 3;\n#endif\n return 2; }", "F");
  if (!HasLocalThings("f([&] { })") || !HasLocalThings("return [] { };") || !HasLocalThings("static int x;") || HasLocalThings("a[1][2] = f()[3]; // static") ) { printf("FAIL local things\n"); failures++; }
  if (!MentionsAny("a; assert(b);", {"assert"}) || MentionsAny("\"assert\" /* assert */", {"assert"})) { printf("FAIL mentions\n"); failures++; }
  Expect("a test added", "TEST(A, b) { return; }\nTEST(A, d) { return; }", "TEST(A, b) { return; }\nTEST(A, c) { return; }\nTEST(A, d) { return; }", "TEST moved TEST");
  Expect("a test edited", "TEST(A, b) { return; }\nTEST(A, c) { return; }", "TEST(A, b) { return; }\nTEST(A, c) { return 1; }", "TEST");
  Expect("a test renamed", "TEST(A, b) { return; }", "TEST(A, c) { return; }", "build");
  if (!MapSource("TEST(A, f(b)) { }").chunks[0].is_macro || MapSource("int F(int a) { }").chunks[0].is_macro || MapSource("API(int) F(int a) { }").chunks[0].is_macro ||
      MapSource("A::A(int a) { }").chunks[0].is_macro || MapSource("struct A { };").chunks[0].is_macro) { printf("FAIL macro heads\n"); failures++; }
  if (std::string head = "int F(A a = {}, int b = 1) "; MapSource(head + "{ return {1}; }").chunks[0].body != std::string("int F(A a = {}, int b = 1) ").size()) { printf("FAIL where a body begins\n"); failures++; }
  for (const char *with : {"__attribute__((flatten)) int F() { }", "[[gnu::flatten]] int F();", "#define HOT __attribute__((hot, __flatten__))\n", "[[ using gnu : flatten ]] int F();"}) {
    if (!HasAttribute(with, "flatten")) { printf("FAIL attribute in %s\n", with); failures++; }
  }
  for (const char *without : {"int flatten(int x) { return flatten(x - 1); }", "// __attribute__((flatten))\nint F();", "a.flatten();", "const char *s = \"(flatten)\";", "Json::flatten(a);"}) {
    if (HasAttribute(without, "flatten")) { printf("FAIL no attribute in %s\n", without); failures++; }
  }
  // What a changed header can matter to: `~` when that can't be told, or the names, then `!` if the header itself has one elsewhere.
  auto header = [&](const char *what, std::string before, std::string after, const std::string &expected) {
    MacroTexts all;
    bool pastes = false;
    CollectMacros(before, all, pastes);
    CollectMacros(after, all, pastes);
    HeaderChange change = CompareHeaders(before, after, all);
    std::string got;
    for (const std::string &name : change.names) got += (got.empty() ? "" : " ") + name + (MentionsWord(change.rest, name) ? "!" : "");
    if (!change.unclear.empty()) got = "~";
    if (got != expected) { printf("FAIL header, %s: `%s` instead of `%s` %s\n", what, got.c_str(), expected.c_str(), change.unclear.c_str()); failures++; }
  };
  const std::string S = "#pragma once\nstruct S : B {\npublic:\n  S(int);\n  int A(int x) const { return x; }\n  %\n  virtual int V();\n  int field = 1;\n  int list[2] = {1, 2};\n  S &operator=(const S &) { return *this; }\n};\nint Free(int);\ninline int Use() { return S(1).A(2); }\n";
  auto with = [&](std::string member) { std::string text = S; return text.replace(text.find('%'), 1, member); };
  header("comment", with(""), with("// more"), "");
  header("member added", with(""), with("int New(const char *begin) const;"), "New");
  header("member with a body", with("int New() { return 1; }"), with("int New() { if (field) { return 2; } return 3; }"), "New");
  header("member removed", with("static std::map<int, int> New(std::function<int(int)> f = {});"), with(""), "New");
  header("overload", with(""), with("int A(long x) const;"), "A!");
  header("overload nobody here calls", with("int New(int);"), with("int New(int);\n  int New(long);"), "New");
  header("called by another member", with("int New(int); int Other() { return New(1); }"), with("int New(int); int New(long); int Other() { return New(1); }"), "New!");
  header("virtual elsewhere", with("virtual int New(int);"), with("virtual int New(int); int New(long);"), "New!");
  header("virtual", with(""), with("virtual int New();"), "~");
  header("override", with(""), with("int New() override;"), "~");
  header("constructor", with(""), with("S(long);"), "~");
  header("destructor", with(""), with("~S();"), "~");
  header("operator", with(""), with("bool operator==(const S &) const;"), "~");
  header("conversion", with(""), with("operator int() const;"), "~");
  header("field", with(""), with("int more;"), "~");
  header("field with a value", with("int more = (1);"), with("int more = (2);"), "~");
  header("function pointer", with(""), with("int (*more)(int);"), "~");
  header("static field", with(""), with("static int more;"), "~");
  header("access", with(""), with("private:"), "~");
  header("friend", with(""), with("friend int New(S);"), "~");
  header("pure", with(""), with("int New() = 0;"), "~");
  header("lambda inside", with("int New() { return 1; }"), with("int New() { return [] { return 1; }(); }"), "~");
  header("static inside", with("int New() { return 1; }"), with("int New() { static int n; return n; }"), "~");
  header("member type", with(""), with("struct New { int a; };"), "~");
  header("base", S, std::string(S).replace(S.find(": B"), 3, ": C"), "~");
  header("macro before it", with("") + "#define V virtual\n", with("V int New();") + "#define V virtual\n", "~");
  header("export macro", "#define API __attribute__((visibility(\"default\")))\n", "#define API __attribute__((visibility(\"default\")))\nAPI int New();\n", "New");
  header("free", "int Free();\n", "int Free();\ninline int New() { return 1; }\n", "New");
  header("free, always compiled", "int Free();\n", "int Free();\nint New() { return 1; }\n", "~");
  header("free, a constructor of", "struct T { T(); };\n", "struct T { T(); };\ninline T::T() { }\n", "~");
  header("free, defined for a class", "struct T { int F(); };\ninline int T::F() { return 1; }\n", "struct T { int F(); };\ninline int T::F() { return 2; }\n", "F");
  header("free, of a virtual one", "struct T { virtual int F(); };\ninline int T::F() { return 1; }\n", "struct T { virtual int F(); };\ninline int T::F() { return 2; }\n", "F!");
  header("in a namespace", "namespace n {\nint F();\n}\n", "namespace n {\nint F();\nint G();\n}\n", "G");
  header("variable", "", "inline int value = F();\n", "~");
  header("variable that looks like it", "", "static T value(1);\n", "~");
  header("variable made of others", "", "T value(a, b * c);\n", "~");
  header("parameters", "", "T value(const U &, int, char *, std::map<int, U> more = {});\n", "value");
  header("template", "", "template <class T> int F(T);\n", "~");
  header("macro", "#define A 1\nint F();\n", "#define A 2\nint F();\n", "A");
  header("macro used here", "#define A 1\ninline int F() { return A; }\n", "#define A 2\ninline int F() { return A; }\n", "A!");
  header("macro used by an #if", "#define A 1\n#if A\nint F();\n#endif\n", "#define A 2\n#if A\nint F();\n#endif\n", "A!");
  header("include", "int F();\n", "#include <map>\nint F();\n", "~");
  header("#if", "int F();\n", "#if B\n#endif\nint F();\n", "~");
  header("order", "int F();\nint G();\n", "int G();\nint F();\n", "F");
  if (HeaderChange change = CompareHeaders("inline int F() { return __LINE__; }\nint G();\n", "\ninline int F() { return __LINE__; }\nint G();\n", {}); change.moved.find("__LINE__") == std::string::npos || !change.names.empty()) { printf("FAIL header, moved\n"); failures++; }
  if (!CanPaste("GetValue", {"Get", "Value"}) || CanPaste("GetValue", {"GetValue", "Get"}) || !CanPaste("a1b", {"a", "1", "b"})) { printf("FAIL pasting\n"); failures++; }
  auto pasted = [&](const char *what, std::string text, const char *name, bool expected) {
    MacroTexts own;
    bool ignored = false;
    CollectMacros(text, own, ignored);
    std::unordered_set<std::string> words;
    CollectPasted({text}, own, {{"__CONCAT", "(a, b) a ## b"}}, words);
    if (CanPaste(name, words) != expected) { printf("FAIL pasted, %s\n", what); failures++; }
  };
  const std::string JOIN = "#define JOIN2(a, b) a##b\n#define JOIN(a, b) JOIN2(a, b)\n";
  pasted("not given", JOIN + "int Get, Value; int x = JOIN(a, b);", "GetValue", false);
  pasted("given", JOIN + "int x = JOIN(Get, Value);", "GetValue", true);
  pasted("inside another", JOIN + "int x = JOIN(F(Get), (Value));", "GetValue", true);
  pasted("by a macro", JOIN + "#define GET(x) JOIN(Get, x)\nint x = GET(Value);", "GetValue", true);
  pasted("a macro given", JOIN + "#define WHAT Value\nint x = JOIN(Get, WHAT);", "GetValue", true);
  pasted("by name", JOIN + "#define LIST(F) F(Get, Value)\nint LIST(JOIN);", "GetValue", true);
  pasted("by name in a macro", JOIN + "#define LIST(F) F(Get, Value)\n#define ALL LIST(JOIN)\nint ALL;", "GetValue", true);
  pasted("a library's", "int __CONCAT(Get, Value);", "GetValue", true);
  auto macros = [&](const char *text, std::vector<std::string> want) {
    std::vector<std::string> words = {"__LINE__"};
    AddMacrosWith(text, words);
    want.insert(want.begin(), "__LINE__");
    if (words != want) { printf("FAIL macros with a word: %s\n", text); failures++; }
  };
  macros("int a;\n#define HERE __LINE__\nint F() { return HERE; }", {"HERE"});
  macros("#define B(x) A(x)\nint F() {\n#  define A(x) \\\n  f(x, __LINE__)\n return 1; }", {"A", "B"});
  macros("// #define A __LINE__\n#define B MY__LINE__\n#undef __LINE__\n#define", {});
  Expect("a new operator", "int F() { return 1; }", "bool operator==(A a, A b) { return 1; }\nint F() { return 1; }", "build");

  Expect("a global", f, "#include <x>\nint g = 1;\nint F(int a) { return a; }\n", "build");
  Expect("an include", f, "#include <y>\nint g;\nint F(int a) { return a; }\n", "build");
  Expect("a macro", "#define A 1\nint F() { return A; }", "#define A 2\nint F() { return A; }", "build");
  Expect("a struct", "struct S { int a; };\nint F() { return 1; }", "struct S { int a, b; };\nint F() { return 1; }", "build");
  Expect("an inline function", "inline int F() { return 1; }", "inline int F() { return 2; }", "build");
  Expect("a template", "template <class T> int F() { return 1; }", "template <class T> int F() { return 2; }", "build");
  Expect("constexpr", "constexpr int F() { return 1; }", "constexpr int F() { return 2; }", "build");
  Expect("a deduced return type", "auto F() { return 1; }", "auto F() { return 2.0; }", "build");
  Expect("a method in its class", "struct S { int F() { return 1; } };", "struct S { int F() { return 2; } };", "build");
  Expect("a lambda in a global", "auto f = [] { return 1; };", "auto f = [] { return 2; };", "build");
  Expect("a changed parameter", "static int F(int a) { return a; }\nint G() { return F(1); }",
         "static int F(long a) { return a; }\nint G() { return F(1); }", "build");
  Expect("a new overload", "int F(long a) { return 1; }\nint G() { return F(1); }",
         "int F(long a) { return 1; }\nint F(int a) { return 2; }\nint G() { return F(1); }", "build");
  Expect("unbalanced braces", "int F() { return 1; }", "int F() { return 1; ", "build");
  Expect("moved into a namespace", "int F() { return 1; }", "namespace N { int F() { return 1; } }", "build");

  const std::string file = "// about\n#include <a>\n#if X\n#include <b>\n#endif\n#include \"c\"\n\nint x;\n";
  if (MapSource(file).preamble_end != file.find("\nint x")) { printf("FAIL the preamble's end\n"); failures++; }

  // ---- Types with the same name.
  auto enums = [&](const char *what, std::vector<EnumInfo> before, std::vector<EnumInfo> after, bool refused) {
    if (CompareEnums(before, after).empty() == refused) { printf("FAIL enums: %s: %s\n", what, CompareEnums(before, after).c_str()); failures++; }
  };
  auto records = [&](const char *what, std::vector<U64> before, std::vector<U64> after, bool refused) {
    auto list = [](const std::vector<U64> &layouts) {
      std::vector<RecordInfo> all;
      for (U64 layout : layouts) { all.push_back({}); all.back().name = "R\x1f_Z1fv"; all.back().layout = layout; }
      return all;
    };
    std::string why = CompareRecords(list(before), list(after));
    if (why.empty() == refused || why.find('\x1f') != std::string::npos) { printf("FAIL records: %s: %s\n", what, why.c_str()); failures++; }
  };
  const EnumInfo pool120 = {"Pool<120>::unnamed enum", {{"PER", 34}}}, pool80 = {"Pool<80>::unnamed enum", {{"PER", 51}}};
  enums("two instantiations", {pool120, pool80}, {pool120, pool80}, false);
  enums("the other way round", {pool120, pool80}, {pool80, pool120}, false);
  enums("one more", {pool80}, {pool120, pool80}, false);
  enums("one changed", {pool120, pool80}, {pool120, {pool80.name, {{"PER", 52}}}}, true);
  enums("a value before the first", {{"unnamed enum", {{"A", 0}, {"B", 1}}}}, {{"unnamed enum", {{"Z", 0}, {"A", 1}, {"B", 2}}}}, true);
  enums("a value after the last", {{"unnamed enum", {{"A", 0}, {"B", 1}}}}, {{"unnamed enum", {{"A", 0}, {"B", 1}, {"C", 2}}}}, false);
  enums("split in two", {{"unnamed enum", {{"A", 0}, {"B", 1}}}}, {{"unnamed enum", {{"A", 0}}}, {"unnamed enum", {{"B", 1}}}}, false);
  enums("a count", {{"E", {{"A", 0}, {"COUNT", 1}}}}, {{"E", {{"A", 0}, {"B", 1}, {"COUNT", 2}}}}, false);
  enums("two blocks, the same", {{"f::E", {{"A", 1}}}, {"f::E", {{"A", 2}}}}, {{"f::E", {{"A", 1}}}, {"f::E", {{"A", 2}}}}, false);
  enums("two blocks, the second changed", {{"f::E", {{"A", 1}}}, {"f::E", {{"A", 2}}}}, {{"f::E", {{"A", 1}}}, {"f::E", {{"A", 1}}}}, true);
  records("the same two", {8, 16}, {8, 16}, false);
  records("the second is now like the first", {8, 16}, {8, 8}, true);
  records("the first is now like the second", {8, 16}, {16, 16}, true);
  records("one gone", {8, 16}, {16}, false);
  records("one more, unlike the others", {8, 16}, {8, 16, 24}, true);

  printf(failures ? "%d failed\n" : "live source tests passed\n", failures);
  return failures != 0;
}
