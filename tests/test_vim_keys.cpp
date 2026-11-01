#include "test_common.hpp"
#include "TextEngine/Editor.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// Plays keys into an Editor in vim mode the way SDL delivers them on a US
// layout: a key-down (unshifted keycode, Shift in mod), then the text event.
// "<Esc>", "<CR>", "<BS>" and "<C-x>" name keys without text.
static void VimKeys(Editor &ed, ResourcePack &res, std::string_view keys)
{
  static const std::string_view shifted_from = "~!@#$%^&*()_+{}|:\"<>?";
  static const std::string_view shifted_to   = "`1234567890-=[]\\;',./";
  for (size_t i = 0; i < keys.size(); i++) {
    SDL_Event ev{};
    ev.type = SDL_EVENT_KEY_DOWN;
    if (keys[i] == '<') {
      size_t end = keys.find('>', i);
      if (end != std::string_view::npos && end > i + 1) {
        std::string_view name = keys.substr(i + 1, end - i - 1);
        if (name == "Esc") ev.key.key = SDLK_ESCAPE;
        else if (name == "CR") ev.key.key = SDLK_RETURN;
        else if (name == "BS") ev.key.key = SDLK_BACKSPACE;
        else if (name.size() == 3 && name.substr(0, 2) == "C-") {
          ev.key.key = (SDL_Keycode)name[2];
          ev.key.mod = SDL_KMOD_CTRL;
        } else name = {};
        if (!name.empty()) {
          ed.Event(ev, res);
          i = end;
          continue;
        }
      }
    }
    char c = keys[i];
    size_t s = shifted_from.find(c);
    if (std::isupper((unsigned char)c)) {
      ev.key.key = (SDL_Keycode)std::tolower((unsigned char)c);
      ev.key.mod = SDL_KMOD_SHIFT;
    } else if (s != std::string_view::npos) {
      ev.key.key = (SDL_Keycode)shifted_to[s];
      ev.key.mod = SDL_KMOD_SHIFT;
    } else {
      ev.key.key = (SDL_Keycode)c;
    }
    ed.Event(ev, res);
    char text[2] = { c, 0 };
    SDL_Event tev{};
    tev.type = SDL_EVENT_TEXT_INPUT;
    tev.text.text = text;
    ed.Event(tev, res);
  }
}

static std::string Escaped(std::string_view s)
{
  std::string out;
  for (char c : s) out += c == '\n' ? std::string("\\n") : std::string(1, c);
  return out;
}

struct VimCase {
  const char *start;   // buffer text
  int line, col;       // where the cursor starts
  const char *keys;
  const char *expect;  // buffer text after
};

// Plays each case on a fresh editor; returns how many came out wrong.
static int RunVimCases(const std::vector<VimCase> &cases)
{
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  int failed = 0;
  for (auto &c : cases) {
    Editor ed(lsp, hl, res, registry);
    ed.vim_mode = true;
    ed.is_focused = true;
    ed.buffer.Insert({0, 0}, c.start);
    ed.cursor_a = ed.cursor_b = { c.line, c.col };
    VimKeys(ed, res, c.keys);
    std::string got = ed.buffer.GetRange(ed.buffer.GetWholeRange());
    if (got != c.expect) {
      std::fprintf(stderr, "  vim keys \"%s\" on \"%s\":\n    got    \"%s\"\n    wanted \"%s\"\n", c.keys, Escaped(c.start).c_str(), Escaped(got).c_str(), Escaped(c.expect).c_str());
      failed++;
    }
  }
  return failed;
}

// Commands typed as SDL delivers them, so a command's key-down can't act
// before its text (the "w" of "viw"), nor its text leak into the next mode.
void test_vim_keys()
{
  std::vector<VimCase> cases = {

    // x, i, a, A
    {"The ccow jumpedd overr the mooon.", 0, 4, "xfdxfrxfox", "The cow jumped over the moon."},
    {"There is text mis this .", 0, 9, "isome <Esc>wweasing<Esc>wifrom <Esc>wwiline<Esc>", "There is some text missing from this line."},
    {"This line is not complete", 0, 0, "A. Thanks!<Esc>", "This line is not complete. Thanks!"},
    // dw, d$, D, counts with operators
    {"There are a some words fun that don't belong.", 0, 10, "dwwwdw", "There are some words that don't belong."},
    {"Keep this. Drop all of this", 0, 10, "d$", "Keep this."},
    {"Keep this. Drop all of this", 0, 10, "D", "Keep this."},
    {"one two three four five", 0, 4, "d2w", "one four five"},
    {"one two three four five", 0, 4, "2dw", "one four five"},
    {"abcdef", 0, 0, "3x", "def"},
    // dd, 2dd, p, P
    {"1\n2\n3\n4", 0, 0, "dd", "2\n3\n4"},
    {"1\n2\n3\n4", 0, 0, "2dd", "3\n4"},
    {"b\na\nc", 0, 0, "ddp", "a\nb\nc"},
    {"a\nc\nb", 2, 0, "ddP", "a\nb\nc"},
    // u, Ctrl+R
    {"abc", 0, 0, "xxu", "bc"},
    {"abc", 0, 0, "xxuu<C-r>", "bc"},
    // r, ~, J
    {"Whan this lime was tuoed in.", 0, 2, "re", "When this lime was tuoed in."},
    {"hello", 0, 0, "5~", "HELLO"},
    {"one\n   two", 0, 0, "J", "one two"},
    // c family
    {"This lubw has a few wptfd.", 0, 5, "cwline<Esc>", "This line has a few wptfd."},
    {"Fix the end of tihs lien", 0, 15, "c$this line<Esc>", "Fix the end of this line"},
    {"Fix the end of tihs lien", 0, 15, "Cthis line<Esc>", "Fix the end of this line"},
    {"replace me", 0, 3, "ccnew<Esc>", "new"},
    {"replace me", 0, 3, "Snew<Esc>", "new"},
    {"cat", 0, 0, "sb<Esc>", "bat"},
    // motions
    {"one two three", 0, 0, "wx", "one wo three"},
    {"one two three", 0, 0, "2wx", "one two hree"},
    {"one two three", 0, 8, "bx", "one wo three"},
    {"one two three", 0, 0, "ex", "on two three"},
    {"one two three", 0, 5, "0x", "ne two three"},
    {"   indented", 0, 8, "^x", "   ndented"},
    {"one two three", 0, 0, "$x", "one two thre"},
    {"a,b,c,d", 0, 0, "f,x", "ab,c,d"},
    {"a,b,c,d", 0, 0, "t,x", ",b,c,d"},
    {"a,b,c,d", 0, 6, "F,x", "a,b,cd"},
    {"a,b,c,d", 0, 6, "T,x", "a,b,c,"},
    {"1\n2\n3\n4\n5", 0, 0, "Gx", "1\n2\n3\n4\n"},
    {"1\n2\n3\n4\n5", 4, 0, "ggx", "\n2\n3\n4\n5"},
    {"1\n2\n3\n4\n5", 0, 0, "3Gx", "1\n2\n\n4\n5"},
    {"1\n2\n3\n4\n5", 0, 0, ":4<CR>x", "1\n2\n3\n\n5"},
    {"1\n2\n3\n4\n5", 0, 0, "jjx", "1\n2\n\n4\n5"},
    {"if (a (b) c) end", 0, 3, "%x", "if (a (b) c end"},
    // search
    {"find the errroor here, errroor there", 0, 0, "/errroor<CR>x", "find the rrroor here, errroor there"},
    {"find the errroor here, errroor there", 0, 0, "/errroor<CR>nx", "find the errroor here, rrroor there"},
    {"find the errroor here, errroor there", 0, 0, "/errroor<CR>nNx", "find the rrroor here, errroor there"},
    {"x foo y foo z", 0, 12, "?foo<CR>x", "x foo y oo z"},
    {"foo bar foo", 0, 0, "*x", "foo bar oo"},
    {"foo bar foo", 0, 8, "#x", "oo bar foo"},
    // o, O
    {"one\nthree", 0, 0, "otwo<Esc>", "one\ntwo\nthree"},
    {"two\nthree", 0, 0, "Oone<Esc>", "one\ntwo\nthree"},
    // yank and put
    {"a) item", 0, 0, "yyp", "a) item\na) item"},
    {"a) item", 0, 0, "YP", "a) item\na) item"},
    {"copy this", 0, 0, "ywP", "copy copy this"},
    {"abc def", 0, 4, "y$0P", "defabc def"},
    // >> << .
    {"x", 0, 0, ">>", "    x"},
    {"        x", 0, 0, "<<", "    x"},
    {"a\nb", 0, 0, ">>j.", "    a\n    b"},
    {"one two three", 0, 0, "dw.", "three"},
    {"aaa bbb ccc", 0, 0, "cwxx<Esc>w.", "xx xx ccc"},
    {"abc\nabc", 0, 0, "xj0.", "bc\nbc"},
    // text objects
    {"some words here", 0, 6, "diw", "some  here"},
    {"some words here", 0, 6, "daw", "some here"},
    {"say \"hello there\" now", 0, 7, "ci\"bye<Esc>", "say \"bye\" now"},
    {"say \"hello there\" now", 0, 7, "da\"", "say now"},
    {"f(a, b)", 0, 3, "di(", "f()"},
    {"f(a, b)", 0, 3, "dib", "f()"},
    {"f(a, b)", 0, 3, "da(", "f"},
    {"x = [1, 2]", 0, 6, "ci[3<Esc>", "x = [3]"},
    {"if { a; }", 0, 6, "diB", "if {}"},
    {"vector<int>", 0, 8, "ci<char<Esc>", "vector<char>"},
    {"a 'quoted' b", 0, 4, "di'", "a '' b"},
    {"some words here", 0, 6, "yiw0P", "wordssome words here"},
    // visual
    {"one two three", 0, 4, "vlld", "one  three"},
    {"one two three", 0, 4, "ved", "one  three"},
    {"one two three", 0, 4, "vex", "one  three"},
    {"one two three", 0, 4, "veyP", "one twotwo three"},
    {"one two three", 0, 4, "vecTWO<Esc>", "one TWO three"},
    {"1\n2\n3\n4", 1, 0, "Vjd", "1\n4"},
    {"1\n2\n3\n4", 1, 0, "Vjyp", "1\n2\n2\n3\n3\n4"},
    {"a\nb", 0, 0, "Vj>", "    a\n    b"},
    {"some words here", 0, 6, "viwd", "some  here"},
    {"f(a, b)", 0, 3, "vi(d", "f()"},
    // dot after visual, then more keys
    {"one two three", 0, 4, "vedx", "one three"},
    {"1\n2\n3", 0, 0, "vdd", "\n2\n3"},
    {"one two three", 0, 4, "vecTWO<Esc>u", "one two three"},
    // macros
    {"a\nb\nc", 0, 0, "qaI- <Esc>jq@a@a", "- a\n- b\n- c"},
    {"a\nb\nc\nd", 0, 0, "qaA;<Esc>jq3@a", "a;\nb;\nc;\nd;"},
    // other d motions
    {"abc def", 0, 4, "d0", "def"},
    {"1\n2\n3", 1, 0, "dG", "1"},
    {"1\n2\n3", 2, 0, "dd", "1\n2"},
    {"1\n2\n3\n4", 3, 0, "Vkd", "1\n2"},
    {"1\n2\n3\n4", 1, 2, "Vjyp", "1\n2\n2\n3\n3\n4"},
    {"abc\ndef", 0, 0, "Vj<Esc>x", "abc\nde"},
    {"1\n2\n3\n4", 0, 0, "2yyGp", "1\n2\n3\n4\n1\n2"},
    {"a\nb\nc", 0, 0, "2>>", "    a\n    b\nc"},
    {"1 2 3 4 5 6 7 8", 0, 0, "2d3w", "7 8"},
    {"one two", 0, 0, "dwxu", "two"},
    {"one two", 0, 0, "cwONE<Esc>u", "one two"},
    {"a\nb", 0, 0, "ddu", "a\nb"},
  };
  assert(RunVimCases(cases) == 0);
}
REGISTER_TEST(test_vim_keys);

// Each ---> exercise of the Vim tutorial plugin, solved with the keys its
// lesson teaches. The exercise text must still be in the tutorial.
void test_vim_tutorial_exercises()
{
  std::ifstream file("extensions/vim-tutorial/main.um");
  assert(file.good());
  std::stringstream text;
  text << file.rdbuf();
  std::string tutorial = text.str();

  std::vector<VimCase> cases = {
    // 1.2 x
    {"---> The ccow jumpedd overr the mooon.", 0, 0, "fcxfdxfrxfox",
     "---> The cow jumped over the moon."},
    // 1.3 i
    {"---> There is text mis this .", 0, 0, "ftisome <Esc>wweasing<Esc>wifrom <Esc>wwiline<Esc>",
     "---> There is some text missing from this line."},
    // 1.4 A, a
    {"---> There is some text missing fro\n     There is some text missing from this line.\n"
     "---> There is also some text miss\n     There is also some text missing here.", 0, 0,
     "Am this line.<Esc>jjAing here.<Esc>",
     "---> There is some text missing from this line.\n     There is some text missing from this line.\n"
     "---> There is also some text missing here.\n     There is also some text missing here."},
    {"---> Tis line neds a few lettrs.", 0, 0, "fTah<Esc>wwlae<Esc>ftftae<Esc>",
     "---> This line needs a few letters."},
    // 2.1 dw
    {"---> There are a some words fun that don't belong paper in this sentence.", 0, 0,
     "/a s<CR>dw/fun<CR>dw/paper<CR>dw",
     "---> There are some words that don't belong in this sentence."},
    // 2.2 d$
    {"---> Somebody typed the end of this line twice. end of this line twice.", 0, 0, "f.ld$",
     "---> Somebody typed the end of this line twice."},
    // 2.5 counts with d
    {"---> this ABC DE line FGHI JK LMN OP of words is Q RS TUV cleaned up.", 0, 0,
     "/abc<CR>d2w/fghi<CR>d4w/q r<CR>3dw",
     "---> this line of words is cleaned up."},
    // 2.6 dd
    {"--->  1)  Roses are red,\n--->  2)  Mud is fun,\n--->  3)  Violets are blue,\n--->  4)  I have a car,\n"
     "--->  5)  Clocks tell time,\n--->  6)  Sugar is sweet\n--->  7)  And so are you.", 0, 0, "jddj2dd",
     "--->  1)  Roses are red,\n--->  3)  Violets are blue,\n--->  6)  Sugar is sweet\n--->  7)  And so are you."},
    // 2.7 u, Ctrl+R
    {"---> Fiix the errors oon thhis line and reeplace them witth undo.", 0, 0,
     "fix/oo<CR>x/hh<CR>x/ee<CR>x/tth<CR>x",
     "---> Fix the errors on this line and replace them with undo."},
    {"---> Fiix the errors oon thhis line and reeplace them witth undo.", 0, 0,
     "fix/oo<CR>x/hh<CR>xuuu<C-r>",
     "---> Fix the errors oon thhis line and reeplace them witth undo."},
    // 3.1 p, P
    {"---> d) can you learn too?\n---> b) violets are blue,\n---> c) intelligence is learned,\n---> a) roses are red,", 0, 0,
     "ddjpjddkkP",
     "---> a) roses are red,\n---> b) violets are blue,\n---> c) intelligence is learned,\n---> d) can you learn too?"},
    // 3.2 r
    {"---> Whan this lime was tuoed in, someone presswd some wrojg keys!", 0, 0,
     "farefmrnfuryforp/swd<CR>lre/jg<CR>rn",
     "---> When this line was typed in, someone pressed some wrong keys!"},
    // 3.3 cw
    {"---> This lubw has a few wptfd that mrrf changing usf the change operator.", 0, 0,
     "fucwine<Esc>/wptfd<CR>cwwords<Esc>/mrrf<CR>cwneed<Esc>/usf<CR>cwusing<Esc>",
     "---> This line has a few words that need changing using the change operator."},
    // 3.4 c$, cc, s
    {"---> The end of this line needs some help to make it like the second.", 0, 0,
     "/some<CR>c$to be corrected using the  c$  command.<Esc>",
     "---> The end of this line needs to be corrected using the  c$  command."},
    {"---> Replace this whole line with your name.", 0, 0, "ccAda<Esc>", "Ada"},
    {"---> A bat sat on the mat.", 0, 0, "fbsc<Esc>", "---> A cat sat on the mat."},
    // 3.5 ~, J
    {"---> vim mode MAKES editing FAST.", 0, 0, "fv~/makes<CR>5~/fast<CR>4~",
     "---> Vim mode makes editing fast."},
    {"---> This sentence was split\n         across two lines.", 0, 0, "J",
     "---> This sentence was split across two lines."},
    // 4.2 / n * (x marks where the cursor went)
    {"---> \"errroor\" is not the way to spell error;  errroor is an error.", 0, 0, "/errroor<CR>nx",
     "---> \"errroor\" is not the way to spell error;  rrroor is an error."},
    {"---> apple pear apple plum apple", 0, 0, "fa*x", "---> apple pear pple plum apple"},
    // 4.3 %
    {"---> This ( is a test line with ('s, ['s ] and {'s } in it. ))", 0, 0, "f(%x",
     "---> This ( is a test line with ('s, ['s ] and {'s } in it. )"},
    // 4.4 f F t
    {"---> Jump to the comma, then the semicolon; then back to the start.", 0, 0, "f,f;F,x",
     "---> Jump to the comma then the semicolon; then back to the start."},
    // 5.1 o, O
    {"---> After typing  o  the cursor is placed on the open line in Insert mode.\n"
     "---> Open up a line above this by typing O, then your text, then <ESC>.", 0, 0, "ohello<Esc>jOworld<Esc>",
     "---> After typing  o  the cursor is placed on the open line in Insert mode.\nhello\nworld\n"
     "---> Open up a line above this by typing O, then your text, then <ESC>."},
    // 5.2 yw P, yy p
    {"---> one two three", 0, 0, "/two<CR>ywP", "---> one two two three"},
    {"---> one two three", 0, 0, "yyp", "---> one two three\n---> one two three"},
    // 5.3 >>
    {"---> Indent this line and then take the indent back.", 0, 0, ">>",
     "    ---> Indent this line and then take the indent back."},
    // 5.4 .
    {"---> bad one bad two bad three bad four", 0, 0, "wdww.w.w.", "---> one two three four"},
    {"---> old car, old house, old shoes", 0, 0, "/old<CR>cwnew<Esc>n.n.",
     "---> new car, new house, new shoes"},
    // 6.1 daw, ciw
    {"---> Delete the extra extra word with daw, and change this WORD with ciw.", 0, 0,
     "/extra w<CR>daw/this w<CR>wciwone<Esc>",
     "---> Delete the extra word with daw, and change this one with ciw."},
    // 6.2 ci"
    {"---> message = \"replace everything in these quotes\";", 0, 0, "ci\"hello<Esc>",
     "---> message = \"hello\";"},
    // 6.3 di( di{
    {"---> print(remove these arguments, 42)", 0, 0, "f(ldi(", "---> print()"},
    {"---> if (ready) { delete everything in the braces }", 0, 0, "f{ldi{", "---> if (ready) {}"},
    // 6.4 yiw
    {"---> copy me:", 0, 0, "wyiw$p", "---> copy me:copy"},
    // 7.1 v
    {"---> This sentence has some unwanted words in it.", 0, 0, "/some<CR>vwwhd",
     "---> This sentence has words in it."},
    // 7.2 V
    {"---> Indent these three lines\n---> with V, j and >,\n---> then delete them all.", 0, 0, "Vjj>",
     "    ---> Indent these three lines\n    ---> with V, j and >,\n    ---> then delete them all."},
    {"---> Indent these three lines\n---> with V, j and >,\n---> then delete them all.", 0, 0, "Vjj>Vjjd", ""},
    // 7.3 vi( viw
    {"---> call(these words) and delete words", 0, 0, "f(lvi(y$p",
     "---> call(these words) and delete wordsthese words"},
    {"---> call(these words) and delete words", 0, 0, "$viwd", "---> call(these words) and delete "},
    // 8.1 macros
    {"---> int a = 1\n---> int b = 2\n---> int c = 3\n---> int d = 4", 0, 0, "qaA;<Esc>jq3@a",
     "---> int a = 1;\n---> int b = 2;\n---> int c = 3;\n---> int d = 4;"},
  };
  for (auto &c : cases) {
    if (tutorial.find(c.start) == std::string::npos) {
      std::fprintf(stderr, "  not in the tutorial: \"%s\"\n", Escaped(c.start).c_str());
      assert(false);
    }
  }
  assert(RunVimCases(cases) == 0);
}
REGISTER_TEST(test_vim_tutorial_exercises);

// "." after each kind of change it can repeat (VimState::LastOpKind), and
// the visual-mode motions; then counts, empty lines and line edges.
void test_vim_keys_dot_repeat_and_visual_motions()
{
  std::vector<VimCase> cases = {
    // . repeats each change
    {"abcdef", 0, 0, "2x.", "ef"},
    {"1\n2\n3\n4\n5", 0, 0, "2dd.", "5"},
    {"1 2 3 4 5", 0, 0, "d2w.", "5"},
    {"ab cd\nab cd", 0, 3, "Dj0w.", "ab \nab "},
    {"(a) (b)", 0, 1, "di(f(l.", "() ()"},
    {"(a) (b)", 0, 1, "ci(x<Esc>f(l.", "(x) (x)"},
    {"aaa bbb ccc", 0, 0, "cwxx<Esc>w.", "xx xx ccc"},
    {"a\nb", 0, 0, "ccnew<Esc>j.", "new\nnew"},
    {"ab cd\nab cd", 0, 3, "Cxy<Esc>j0w.", "ab xy\nab xy"},
    {"abc abc", 0, 0, "sX<Esc>w.", "Xbc Xbc"},
    {"abc abc", 0, 0, "~w.", "Abc Abc"},
    {"abc abc", 0, 0, "2~w.", "ABc ABc"},
    {"a\nb\nc", 0, 0, "J.", "a b c"},
    {"a\nb", 0, 0, ">>j.", "    a\n    b"},
    {"        a\n        b", 0, 0, "<<j.", "    a\n    b"},
    {"x", 0, 0, "yyp.", "x\nx\nx"},
    {"x", 0, 0, "yyP.", "x\nx\nx"},
    {"abc", 0, 0, "rXl.", "XXc"},
    // . with nothing to repeat, or nothing left to change
    {"abc", 0, 0, ".", "abc"},
    {"ab", 0, 0, "x.x", ""},
    // ~ and r on an empty line change nothing, and the cursor stays usable
    {"\nab", 0, 0, "~jx", "\nb"},
    {"\nab", 0, 0, "~.jx", "\nb"},
    {"\nab", 0, 0, "rxjx", "\nb"},
    {"\nab", 0, 0, "~iX<Esc>", "X\nab"},
    {"\nab", 0, 0, "~p", "\nab"},
    // visual mode motions
    {"one two three", 0, 8, "vbd", "one hree"},
    {"one two three", 0, 8, "vhhd", "one twhree"},
    {"one two three", 0, 4, "v2ld", "one  three"},
    {"one two three", 0, 4, "v0d", "wo three"},
    {"   one two", 0, 8, "v^d", "   o"},
    {"one two three", 0, 4, "v$d", "one "},
    {"1\n2\n3", 0, 0, "vGd", ""},
    {"1\n2\n3", 2, 0, "Vkd", "1"},
    {"f(a, b)", 0, 1, "v%d", "f"},
    {"        a\n        b", 0, 0, "Vj<", "    a\n    b"},
    {"one two", 0, 0, "vwd", "wo"},
    {"one\ntwo", 0, 0, "vjd", "wo"},
  };
  assert(RunVimCases(cases) == 0);

  // ~ (and its repeat) on an empty line leaves the cursor on the line, not at
  // column -1.
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.vim_mode = true;
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "\nab");
  ed.cursor_a = ed.cursor_b = {0, 0};
  VimKeys(ed, res, "~");
  assert(ed.cursor_a.line == 0 && ed.cursor_a.column == 0);
  VimKeys(ed, res, ".");
  assert(ed.cursor_a.line == 0 && ed.cursor_a.column == 0);
}
REGISTER_TEST(test_vim_keys_dot_repeat_and_visual_motions);
