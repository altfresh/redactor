// The Umka Lessons extension, end to end: a real app, a small course in the
// project folder, and the Umka interpreter that ships with the editor.
#include "test_app.hpp"
#include "Ext/Extension.hpp"

namespace {

const char *kManifest = R"JSON([
  {"id": "01_hello", "name": "Hello", "path": "exercises/01_hello.um", "solution": "solutions/01_hello.um",
   "mode": "exact", "input": "", "expected": "Hello Umka!", "hint": "printf prints a line."},
  {"id": "02_double", "name": "Double", "path": "exercises/02_double.um", "solution": "solutions/02_double.um",
   "mode": "exact", "input": "21\n", "expected": "42", "hint": "Multiply by two."},
  {"id": "03_words", "name": "Words", "path": "exercises/03_words.um", "solution": "solutions/03_words.um",
   "mode": "regex", "input": "", "patterns": ["total:\\s*3", "^Hello"], "hint": "Count them."},
  {"id": "04_loop", "name": "Forever", "path": "exercises/04_loop.um", "solution": "solutions/04_loop.um",
   "mode": "exact", "input": "", "expected": "done", "hint": "Stop the loop."}
])JSON";

const char *kHelloStarter =
  "// Task:     Print Hello Umka!\n\n// I AM NOT DONE   <- delete this line when you are ready to check your work\n\n"
  "fn main() {\n    // TODO: print it\n}\n";
const char *kHelloSolved = "fn main() {\n    printf(\"Hello Umka!\\n\")\n}\n";
const char *kDoubleSolved = "fn main() {\n    var n: int32\n    scanf(\"%d\", &n)\n    printf(\"%d\\n\", n * 2)\n}\n";
const char *kDoubleWrong = "fn main() {\n    var n: int32\n    scanf(\"%d\", &n)\n    printf(\"%d\\n\", n + 2)\n}\n";
const char *kWordsSolved = "fn main() {\n    printf(\"Hello\\nwords total: 3\\n\")\n}\n";
const char *kLoopStarter = "fn main() {\n    for true {\n    }\n}\n";
const char *kBroken = "fn main() {\n    printf(\"unterminated\n}\n";

void WriteFile(const std::filesystem::path &p, const std::string &text)
{
  std::filesystem::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

// Every text and button label in a panel.
void Collect(const DeclarativeWidget &w, std::vector<const DeclarativeWidget *> &out)
{
  out.push_back(&w);
  for (const DeclarativeWidget &child : w.children) Collect(child, out);
}

struct Lessons
{
  TestApp &t;
  const std::string panel_id = "umka-lessons/course";

  // The panel on screen (opening a folder shows the file tree instead).
  void Show()
  {
    RedactorWindow &w = t.Window();
    w.layout.show_sidebar = true;
    w.layout.show_sidebar_panel = true;
    w.sidebar_view = SidebarViewKind::PLUGIN_PANEL;
    w.plugin_panel = panel_id;
    t.Frames(3);
  }

  explicit Lessons(TestApp &app) : t(app)
  {
    bool found = false;
    for (Ext &ext : t.app->ext_host.extensions) {
      if (ext.name == "umka-lessons") found = ext.is_enabled;  // turned on in the user config
    }
    assert(found);
    RedactorWindow &w = t.Window();
    w.layout.show_sidebar = true;
    w.layout.show_sidebar_panel = true;
    w.sidebar_view = SidebarViewKind::PLUGIN_PANEL;
    w.plugin_panel = panel_id;
    t.Frames(3);
  }

  std::vector<const DeclarativeWidget *> Widgets()
  {
    std::vector<const DeclarativeWidget *> all;
    auto it = t.app->ext_host.panels.find(panel_id);
    if (it != t.app->ext_host.panels.end() && it->second.has_root) Collect(it->second.root, all);
    return all;
  }
  bool Says(const std::string &part)
  {
    for (const DeclarativeWidget *w : Widgets()) {
      if (w->text.find(part) != std::string::npos) return true;
    }
    return false;
  }
  bool WaitFor(const std::string &part, int frames = 600)
  {
    return t.FramesUntil([&] { return Says(part); }, frames);
  }
  bool HasButton(const std::string &id)
  {
    for (const DeclarativeWidget *w : Widgets()) {
      if (w->id == id && w->kind == WidgetKind::BUTTON) return true;
    }
    return false;
  }
  void Click(const std::string &id)
  {
    for (const DeclarativeWidget *w : Widgets()) {
      if (w->id == id && w->on_click) {
        w->on_click(w->id, "");
        break;
      }
    }
    t.Frames(3);
  }
  void Run(const char *command)
  {
    assert(t.Command(command));
    t.Frames(2);
  }
};

TestApp::Files CourseFiles()
{
  return {
    {"exercises.json", kManifest},
    {"exercises/01_hello.um", kHelloStarter},
    {"exercises/02_double.um", kDoubleWrong},
    {"exercises/03_words.um", kWordsSolved},
    {"exercises/04_loop.um", kLoopStarter},
    {"solutions/01_hello.um", kHelloSolved},
    {"docs/explanations/01_hello.md", "# Hello\nprintf writes a line.\n"},
  };
}

} // namespace

// The panel shows the course and the current exercise with its Task line; an
// exercise still marked "I AM NOT DONE" is not run.
void test_lessons_show_course_and_hold_unfinished_exercises()
{
  TestApp::UserConfig("extensions_enabled = [\"umka-lessons\"]");
  TestApp t(CourseFiles());
  Lessons lessons(t);
  assert(lessons.Says("0 of 4 done"));
  assert(lessons.Says("01_hello: Hello"));
  assert(lessons.Says("Print Hello Umka!"));       // the file's Task line
  assert(lessons.Says("exercises/01_hello.um"));
  assert(lessons.HasButton("check") && lessons.HasButton("hint") && lessons.HasButton("select:3"));
  assert(!lessons.HasButton("solution"));          // not before a failed check

  lessons.Run("umkaLessons.check");
  assert(lessons.Says("Delete the '// I AM NOT DONE' line"));
  assert(lessons.Says("0 of 4 done"));
  // Prose is wrapped: the sentence is on several lines, none wider than the panel.
  assert(lessons.Says("ready to"));
  for (const DeclarativeWidget *w : lessons.Widgets()) assert(w->text.size() < 50 || w->text.find("exercises/") == std::string::npos);

  lessons.Click("hint");
  assert(lessons.Says("printf prints a line."));
}
REGISTER_TEST(test_lessons_show_course_and_hold_unfinished_exercises);

// A passing check marks the exercise done and remembers it; a wrong one shows
// expected against yours and offers the solution; the exercise's input is given
// to the program; a regex exercise needs every pattern.
void test_lessons_check_exercises()
{
  TestApp::UserConfig("extensions_enabled = [\"umka-lessons\"]");
  TestApp t(CourseFiles());
  Lessons lessons(t);

  WriteFile(t.workspace / "exercises/01_hello.um", kHelloSolved);
  lessons.Run("umkaLessons.check");
  assert(lessons.WaitFor("Passed!"));
  assert(lessons.Says("1 of 4 done") && lessons.Says("[done] 01_hello"));
  assert(lessons.HasButton("next"));
  assert(TestApp::ReadFile(t.workspace / ".redactor/plugins/umka-lessons/progress.txt") == "01_hello\n");

  // Next: the first one not done, opened in the editor.
  lessons.Click("next");
  assert(lessons.Says("02_double: Double"));
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == (t.workspace / "exercises/02_double.um").string(); }));

  // A wrong answer: what was expected and what came out.
  lessons.Run("umkaLessons.check");
  assert(lessons.WaitFor("not what the exercise expects"));
  assert(lessons.Says("--- expected ---") && lessons.Says("--- yours ---"));
  assert(lessons.Says("23"));                       // 21 + 2
  assert(lessons.HasButton("solution"));
  assert(lessons.Says("1 of 4 done"));

  // Fixed (the 21 on stdin is doubled): it passes.
  WriteFile(t.workspace / "exercises/02_double.um", kDoubleSolved);
  lessons.Run("umkaLessons.check");
  assert(lessons.WaitFor("Passed!"));
  assert(lessons.Says("2 of 4 done"));

  // A regex exercise.
  lessons.Click("select:2");
#if REDACTOR_QUICKJS  // regex.um runs on JsRegex
  lessons.Run("umkaLessons.check");
  assert(lessons.WaitFor("Passed!"));
  assert(lessons.Says("3 of 4 done"));
  WriteFile(t.workspace / "exercises/03_words.um", "fn main() {\n    printf(\"Hello\\nwords total: 4\\n\")\n}\n");
  lessons.Run("umkaLessons.check");
  assert(lessons.WaitFor("nothing matching: total:"));
#endif

  // A program that doesn't compile shows the interpreter's message.
  WriteFile(t.workspace / "exercises/03_words.um", kBroken);
  lessons.Run("umkaLessons.check");
  assert(lessons.WaitFor("stopped with an error"));
}
REGISTER_TEST(test_lessons_check_exercises);

// Saving an exercise checks it (like rustlings' watch); an endless loop is
// stopped after the time limit, not left running.
void test_lessons_check_on_save_and_time_limit()
{
  TestApp::UserConfig("extensions_enabled = [\"umka-lessons\"]");
  TestApp t(CourseFiles());
  Lessons lessons(t);

  std::string hello = (t.workspace / "exercises/01_hello.um").string();
  OpenFile(t.Window(), hello);
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == hello; }));
  Editor *ed = t.ActiveEditor();
  ed->is_focused = true;
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), kHelloSolved);
  assert(t.Command("workbench.action.saveFile"));
  assert(lessons.WaitFor("Passed!"));
  assert(lessons.Says("1 of 4 done"));

  lessons.Click("select:3");
  WriteFile(t.workspace / "exercises/04_loop.um", kLoopStarter);
  lessons.Run("umkaLessons.check");
  assert(lessons.Says("Checking..."));
  assert(lessons.WaitFor("Timed out after 5 seconds", 2000));
  assert(lessons.Says("1 of 4 done"));
}
REGISTER_TEST(test_lessons_check_on_save_and_time_limit);

// Explain opens the exercise's explanation, the solution opens its file, and
// progress is read back when the course loads again.
void test_lessons_explain_solution_and_progress()
{
  TestApp::UserConfig("extensions_enabled = [\"umka-lessons\"]");
  TestApp t(CourseFiles());
  Lessons lessons(t);
  WriteFile(t.workspace / ".redactor/plugins/umka-lessons/progress.txt", "02_double\n03_words\n");
  lessons.Run("umkaLessons.reload");
  assert(lessons.Says("2 of 4 done"));
  assert(lessons.Says("01_hello: Hello"));   // the first one not done is current

  lessons.Click("explain");
  assert(t.FramesUntil([&] { return t.ActiveEditor() && TestApp::Text(*t.ActiveEditor()).find("printf writes a line.") != std::string::npos; }));

  // A failed check offers the solution.
  WriteFile(t.workspace / "exercises/01_hello.um", "fn main() {\n    printf(\"Hello\\n\")\n}\n");
  lessons.Run("umkaLessons.check");
  assert(lessons.WaitFor("not what the exercise expects"));
  lessons.Click("solution");
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == (t.workspace / "solutions/01_hello.um").string(); }));
}
REGISTER_TEST(test_lessons_explain_solution_and_progress);

// Not a course folder: the panel says what to do instead of failing.
void test_lessons_without_a_course()
{
  TestApp::UserConfig("extensions_enabled = [\"umka-lessons\"]");
  TestApp t({{"readme.txt", "no course here\n"}});
  Lessons lessons(t);
  assert(lessons.Says("Open the folder of an Umka course"));
  assert(lessons.HasButton("reload"));
  assert(!lessons.HasButton("check"));
}
REGISTER_TEST(test_lessons_without_a_course);

// Start the course: the course that comes with the editor is installed in the
// user's course folder and opened as the project, and the panel shows it; a
// second start finds it there; opening another folder reloads the panel.
void test_lessons_start_the_bundled_course()
{
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "test_lessons_bundled";
  fs::remove_all(base);
  fs::create_directories(base / "bundled" / "umka" / "exercises");
  fs::create_directories(base / "bundled" / "umka" / "solutions");
  WriteFile(base / "bundled" / "umka" / "exercises.json",
    R"JSON([{"id": "01_hello", "name": "Hello", "path": "exercises/01_hello.um", "solution": "solutions/01_hello.um",
             "mode": "exact", "input": "", "expected": "Hello Umka!", "hint": "printf prints a line."}])JSON");
  WriteFile(base / "bundled" / "umka" / "exercises" / "01_hello.um", kHelloStarter);
  WriteFile(base / "bundled" / "umka" / "solutions" / "01_hello.um", kHelloSolved);
  ScriptHost::SetCourseDirs((base / "bundled").string(), (base / "courses").string());

  {
    TestApp::UserConfig("extensions_enabled = [\"umka-lessons\"]");
    TestApp t({{"readme.txt", "no course here\n"}});
    Lessons lessons(t);
    assert(lessons.Says("Open the folder of an Umka course"));
    assert(lessons.HasButton("start") && !lessons.HasButton("check"));

    lessons.Click("start");
    std::string installed = (base / "courses" / "umka").string();
    assert(t.FramesUntil([&] { return GetProjectRoot(t.Window()) == installed; }));
    assert(fs::is_regular_file(base / "courses" / "umka" / "exercises" / "01_hello.um"));
    assert(t.Window().sidebar_view == SidebarViewKind::FILE_TREE);   // a new folder shows its files
    lessons.Show();
    assert(lessons.WaitFor("0 of 1 done"));
    assert(lessons.Says("01_hello: Hello") && lessons.HasButton("check"));

    // Solve it there: it is the learner's copy that is checked, and kept.
    WriteFile(base / "courses" / "umka" / "exercises" / "01_hello.um", kHelloSolved);
    lessons.Run("umkaLessons.check");
    assert(lessons.WaitFor("Passed!"));
    assert(lessons.Says("1 of 1 done"));

    // Another folder: the panel follows it instead of showing the old course.
    std::string other = (base / "other").string();
    fs::create_directories(base / "other");
    t.Window().open_file_que.Send({(U8 *)other.data(), other.size()});
    assert(t.FramesUntil([&] { return GetProjectRoot(t.Window()) == other; }));
    lessons.Show();
    assert(lessons.WaitFor("Open the folder of an Umka course"));

    // Starting again finds the course as the learner left it.
    lessons.Run("umkaLessons.start");
    assert(t.FramesUntil([&] { return GetProjectRoot(t.Window()) == installed; }));
    lessons.Show();
    assert(lessons.WaitFor("1 of 1 done"));
    assert(TestApp::ReadFile(base / "courses" / "umka" / "exercises" / "01_hello.um") == kHelloSolved);
  }

  ScriptHost::SetCourseDirs("", "");
  fs::remove_all(base);
}
REGISTER_TEST(test_lessons_start_the_bundled_course);
