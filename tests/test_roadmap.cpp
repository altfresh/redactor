#include "test_common.hpp"
#include "Redactor/RoadmapView.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

void test_roadmap_toml_parse_and_serialize()
{
  const char *sample_toml = R"(
# Sample roadmap configuration
title = "Test Project Roadmap"
version = "2.1.0"

[[milestone]]
id = "m-alpha"
title = "Alpha Release"
description = "Core engine & parser"
target_version = "v2.0-alpha"
target_date = "2026-11-15"

[[milestone]]
id = "m-beta"
title = "Beta Release"
target_version = "v2.0-beta"
target_date = "2027-01-20"

[[feature]]
id = "feat-lexer"
title = "Zero-Copy Lexer"
description = "Fast UTF-8 token stream\nwith line tracking"
status = "complete"
priority = "critical"
milestone = "m-alpha"
tags = ["parser", "core"]
depends_on = []
links = ["src/Lexer.cpp:42", "src/Lexer.hpp:10"]

[[feature]]
id = "feat-ast"
title = "AST Arena Builder"
description = "Chunked arena allocation for AST nodes"
status = "in_progress"
priority = "high"
milestone = "m-alpha"
tags = ["parser", "memory"]
depends_on = ["feat-lexer"]
links = ["src/Ast.cpp:120"]
)";

  RoadmapView rv;
  std::string err;
  bool ok = rv.ParseToml(sample_toml, &err);
  assert(ok);
  assert(err.empty());
  assert(rv.doc.title == "Test Project Roadmap");
  assert(rv.doc.version == "2.1.0");
  assert(rv.doc.milestones.size() == 2);
  assert(rv.doc.features.size() == 2);

  assert(rv.doc.milestones[0].id == "m-alpha");
  assert(rv.doc.milestones[0].title == "Alpha Release");
  assert(rv.doc.milestones[0].target_version == "v2.0-alpha");
  assert(rv.doc.milestones[0].target_date == "2026-11-15");

  const RoadmapFeature *f1 = rv.FindFeature("feat-lexer");
  assert(f1 != nullptr);
  assert(f1->title == "Zero-Copy Lexer");
  assert(f1->description == "Fast UTF-8 token stream\nwith line tracking");
  assert(f1->status == FeatureStatus::COMPLETE);
  assert(f1->priority == FeaturePriority::CRITICAL);
  assert(f1->milestone_id == "m-alpha");
  assert(f1->tags.size() == 2 && f1->tags[0] == "parser" && f1->tags[1] == "core");
  assert(f1->links.size() == 2);
  assert(f1->links[0].file == "src/Lexer.cpp" && f1->links[0].line == 42);
  assert(f1->links[1].file == "src/Lexer.hpp" && f1->links[1].line == 10);

  // Round-trip serialization
  std::string serialized = rv.SerializeToml();
  RoadmapView rv2;
  assert(rv2.ParseToml(serialized, &err));
  assert(rv2.doc.title == rv.doc.title);
  assert(rv2.doc.version == rv.doc.version);
  assert(rv2.doc.milestones.size() == 2);
  assert(rv2.doc.features.size() == 2);

  const RoadmapFeature *f2 = rv2.FindFeature("feat-ast");
  assert(f2 != nullptr);
  assert(f2->status == FeatureStatus::IN_PROGRESS);
  assert(f2->priority == FeaturePriority::HIGH);
  assert(f2->depends_on.size() == 1 && f2->depends_on[0] == "feat-lexer");
  assert(f2->links.size() == 1 && f2->links[0].Format() == "src/Ast.cpp:120");
}
REGISTER_TEST(test_roadmap_toml_parse_and_serialize);

void test_roadmap_progress_and_milestones()
{
  RoadmapView rv;
  auto &m1 = rv.AddMilestone("Milestone 1", "v1.0", "2026-12-01", "First phase");
  std::string m1_id = m1.id;
  auto &m2 = rv.AddMilestone("Milestone 2", "v1.1", "2027-02-01", "Second phase");
  std::string m2_id = m2.id;

  rv.AddFeature("Feature A", m1_id, FeaturePriority::HIGH, FeatureStatus::COMPLETE);
  rv.AddFeature("Feature B", m1_id, FeaturePriority::MEDIUM, FeatureStatus::COMPLETE);
  rv.AddFeature("Feature C", m1_id, FeaturePriority::LOW, FeatureStatus::IN_PROGRESS);
  rv.AddFeature("Feature D", m1_id, FeaturePriority::CRITICAL, FeatureStatus::PLANNED);
  rv.AddFeature("Feature E", m2_id, FeaturePriority::HIGH, FeatureStatus::BLOCKED);

  MilestoneProgress mp1 = rv.ComputeMilestoneProgress(m1_id);
  assert(mp1.total == 4);
  assert(mp1.complete == 2);
  assert(mp1.in_progress == 1);
  assert(mp1.planned == 1);
  assert(mp1.blocked == 0);
  assert(mp1.completion_percent == 50);

  MilestoneProgress overall = rv.ComputeOverallProgress();
  assert(overall.total == 5);
  assert(overall.complete == 2);
  assert(overall.in_progress == 1);
  assert(overall.planned == 1);
  assert(overall.blocked == 1);
  assert(overall.completion_percent == 40);

  // Removing a milestone unassigns its features without deleting them
  assert(rv.RemoveMilestone(m1_id));
  assert(rv.FindMilestone(m1_id) == nullptr);
  assert(rv.doc.features.size() == 5);
  assert(rv.doc.features[0].milestone_id.empty());
}
REGISTER_TEST(test_roadmap_progress_and_milestones);

void test_roadmap_workflow_and_mutations()
{
  RoadmapView rv;
  auto &f = rv.AddFeature("Implement Feature Tracker", "", FeaturePriority::LOW, FeatureStatus::PLANNED);
  std::string fid = f.id;

  // Status workflow cycle: PLANNED -> IN_PROGRESS -> COMPLETE -> BLOCKED -> PLANNED
  assert(rv.FindFeature(fid)->status == FeatureStatus::PLANNED);
  rv.CycleFeatureStatus(fid);
  assert(rv.FindFeature(fid)->status == FeatureStatus::IN_PROGRESS);
  rv.CycleFeatureStatus(fid);
  assert(rv.FindFeature(fid)->status == FeatureStatus::COMPLETE);
  rv.CycleFeatureStatus(fid);
  assert(rv.FindFeature(fid)->status == FeatureStatus::BLOCKED);
  rv.CycleFeatureStatus(fid);
  assert(rv.FindFeature(fid)->status == FeatureStatus::PLANNED);

  // Priority workflow cycle: LOW -> MEDIUM -> HIGH -> CRITICAL -> LOW
  assert(rv.FindFeature(fid)->priority == FeaturePriority::LOW);
  rv.CycleFeaturePriority(fid);
  assert(rv.FindFeature(fid)->priority == FeaturePriority::MEDIUM);
  rv.CycleFeaturePriority(fid);
  assert(rv.FindFeature(fid)->priority == FeaturePriority::HIGH);
  rv.CycleFeaturePriority(fid);
  assert(rv.FindFeature(fid)->priority == FeaturePriority::CRITICAL);
  rv.CycleFeaturePriority(fid);
  assert(rv.FindFeature(fid)->priority == FeaturePriority::LOW);

  // Tags & Source Links
  assert(rv.AddTag(fid, "ui"));
  assert(rv.AddTag(fid, "roadmap"));
  assert(!rv.AddTag(fid, "ui")); // duplicate ignored
  assert(rv.GetAllTags() == (std::vector<std::string>{"roadmap", "ui"}));
  assert(rv.RemoveTag(fid, "ui"));
  assert(rv.GetAllTags() == (std::vector<std::string>{"roadmap"}));

  SourceLink sl = SourceLink::Parse("src/Redactor/RoadmapView.cpp:108");
  assert(sl.file == "src/Redactor/RoadmapView.cpp");
  assert(sl.line == 108);
  assert(sl.Format() == "src/Redactor/RoadmapView.cpp:108");

  SourceLink no_line = SourceLink::Parse("README.md");
  assert(no_line.file == "README.md");
  assert(no_line.line == 1);

  assert(rv.AddSourceLink(fid, sl.file, sl.line));
  assert(!rv.AddSourceLink(fid, sl.file, sl.line)); // duplicate rejected
  assert(rv.FindFeature(fid)->links.size() == 1);
  assert(rv.RemoveSourceLink(fid, 0));
  assert(rv.FindFeature(fid)->links.empty());
}
REGISTER_TEST(test_roadmap_workflow_and_mutations);

void test_roadmap_dependencies_and_cycles()
{
  RoadmapView rv;
  std::string id_a = rv.AddFeature("Base Layer", "", FeaturePriority::HIGH, FeatureStatus::IN_PROGRESS).id;
  std::string id_b = rv.AddFeature("Middle Layer", "", FeaturePriority::HIGH, FeatureStatus::PLANNED).id;
  std::string id_c = rv.AddFeature("Top Layer", "", FeaturePriority::MEDIUM, FeatureStatus::PLANNED).id;

  // B depends on A, C depends on B
  assert(rv.AddDependency(id_b, id_a));
  assert(rv.AddDependency(id_c, id_b));

  // Self-dependency and cycles are rejected
  assert(!rv.AddDependency(id_a, id_a));
  assert(rv.WouldCreateCycle(id_a, id_b));
  assert(rv.WouldCreateCycle(id_a, id_c));
  assert(!rv.AddDependency(id_a, id_c));
  assert(!rv.HasDependencyCycle());

  // Unmet dependencies check
  assert(rv.HasUnmetDependencies(id_b));
  assert(rv.GetUnmetDependencies(id_b) == std::vector<std::string>{id_a});
  assert(rv.GetDependents(id_a) == std::vector<std::string>{id_b});

  // Completing A satisfies B's dependency
  rv.SetFeatureStatus(id_a, FeatureStatus::COMPLETE);
  assert(!rv.HasUnmetDependencies(id_b));
  assert(rv.HasUnmetDependencies(id_c)); // B is still PLANNED

  // Removing B cleans up C's depends_on
  assert(rv.RemoveFeature(id_b));
  assert(rv.FindFeature(id_c)->depends_on.empty());
}
REGISTER_TEST(test_roadmap_dependencies_and_cycles);

void test_roadmap_filtering_and_search()
{
  RoadmapView rv;
  std::string m1 = rv.AddMilestone("v1.0", "1.0").id;
  std::string f1 = rv.AddFeature("Syntax Highlighting", m1, FeaturePriority::HIGH, FeatureStatus::COMPLETE).id;
  rv.AddTag(f1, "editor");
  rv.AddSourceLink(f1, "src/Ext/Treesitter.cpp", 15);

  std::string f2 = rv.AddFeature("Terminal Emulator", m1, FeaturePriority::MEDIUM, FeatureStatus::IN_PROGRESS).id;
  rv.AddTag(f2, "terminal");

  std::string f3 = rv.AddFeature("Cloud Sync", "", FeaturePriority::LOW, FeatureStatus::PLANNED).id;
  rv.AddTag(f3, "cloud");

  assert(rv.GetFilteredFeatureIndices().size() == 3);

  // Filter by status
  rv.status_filter = FeatureStatus::COMPLETE;
  auto idx = rv.GetFilteredFeatureIndices();
  assert(idx.size() == 1 && rv.doc.features[idx[0]].id == f1);
  rv.ClearFilters();

  // Filter by unassigned milestone
  rv.milestone_filter = "__unassigned__";
  idx = rv.GetFilteredFeatureIndices();
  assert(idx.size() == 1 && rv.doc.features[idx[0]].id == f3);
  rv.ClearFilters();

  // Filter by tag
  rv.tag_filter = "terminal";
  idx = rv.GetFilteredFeatureIndices();
  assert(idx.size() == 1 && rv.doc.features[idx[0]].id == f2);
  rv.ClearFilters();

  // Search by linked file name
  rv.filter_input.buf = "treesitter.cpp";
  idx = rv.GetFilteredFeatureIndices();
  assert(idx.size() == 1 && rv.doc.features[idx[0]].id == f1);
  rv.ClearFilters();
}
REGISTER_TEST(test_roadmap_filtering_and_search);

void test_roadmap_file_persistence_and_raii_snapshot()
{
  namespace fs = std::filesystem;
  fs::path tmp_root = fs::temp_directory_path() / "redactor_roadmap_test_ws";
  fs::remove_all(tmp_root);

  RoadmapView rv;
  rv.LoadForWorkspace(tmp_root.string());
  rv.doc.title = "Workspace Roadmap";
  std::string ms_id = rv.AddMilestone("Phase 1", "v1.0", "2026-12-31").id;
  std::string feat_id = rv.AddFeature("RAII Primitives", ms_id, FeaturePriority::CRITICAL, FeatureStatus::COMPLETE).id;
  rv.AddSourceLink(feat_id, "src/Basics/RefCnt.hpp", 8);
  assert(rv.SaveToFile());
  assert(fs::exists(tmp_root / ".redactor" / "roadmap.toml"));

  // Test RefCnt<RoadmapDocument> snapshot
  RefCnt<RoadmapDocument> snap = rv.GetSnapshot();
  assert(snap);
  assert(snap->title == "Workspace Roadmap");
  assert(snap->features.size() == 1);

  // Reload into fresh instance
  RoadmapView rv2;
  assert(rv2.LoadForWorkspace(tmp_root.string()));
  assert(rv2.doc.title == "Workspace Roadmap");
  assert(rv2.doc.milestones.size() == 1);
  assert(rv2.doc.features.size() == 1);
  assert(rv2.doc.features[0].links.size() == 1);
  assert(rv2.doc.features[0].links[0].file == "src/Basics/RefCnt.hpp");
  assert(rv2.doc.features[0].links[0].line == 8);

  fs::remove_all(tmp_root);
}
REGISTER_TEST(test_roadmap_file_persistence_and_raii_snapshot);

static void _WriteText(const std::filesystem::path &path, const std::string &text)
{
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

static std::string _ReadText(const std::filesystem::path &path)
{
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

// A roadmap.toml that doesn't parse is never replaced by the (empty) roadmap
// shown in its place, and the error is kept to show.
void test_roadmap_broken_file_is_not_overwritten()
{
  std::filesystem::path root = TestTempDir("roadmap_broken");
  std::filesystem::path file = root / ".redactor" / "roadmap.toml";
  std::string broken = "title = \"Mine\"\n[[feature]]\nid = \"a\"\ntitle = \"unterminated\n";
  _WriteText(file, broken);

  RoadmapView rv;
  assert(!rv.LoadForWorkspace(root.string()));
  assert(rv.load_failed);
  assert(!rv.last_error.empty());

  rv.AddFeature("Added while broken");
  assert(!rv.SaveToFile());
  assert(_ReadText(file) == broken);

  // Fixed by hand: Reload loads it and saving works again.
  _WriteText(file, "title = \"Mine\"\n[[feature]]\nid = \"a\"\ntitle = \"fixed\"\n");
  assert(rv.LoadForWorkspace(root.string()));
  assert(!rv.load_failed && rv.last_error.empty());
  assert(rv.doc.features.size() == 1 && rv.doc.features[0].title == "fixed");
  rv.AddFeature("Second");
  assert(rv.SaveToFile());
}
REGISTER_TEST(test_roadmap_broken_file_is_not_overwritten);

// Edited on disk since it was loaded ("Edit TOML", another window): a change
// made in the view doesn't overwrite it; the file is reloaded instead.
void test_roadmap_save_does_not_overwrite_changes_on_disk()
{
  std::filesystem::path root = TestTempDir("roadmap_changed");
  std::filesystem::path file = root / ".redactor" / "roadmap.toml";
  _WriteText(file, "title = \"T\"\n[[feature]]\nid = \"a\"\ntitle = \"A\"\n");

  RoadmapView rv;
  assert(rv.LoadForWorkspace(root.string()));
  assert(!rv.ChangedOnDisk());

  std::string by_hand = "title = \"T\"\n[[feature]]\nid = \"a\"\ntitle = \"A\"\n\n[[feature]]\nid = \"b\"\ntitle = \"Added by hand\"\n";
  _WriteText(file, by_hand);
  assert(rv.ChangedOnDisk());

  rv.CycleFeatureStatus("a");
  assert(!rv.SaveToFile());
  assert(_ReadText(file) == by_hand);
  assert(!rv.last_error.empty());
  assert(rv.FindFeature("b") != nullptr);

  // Now in step with the file: the next change saves.
  assert(rv.CycleFeatureStatus("b"));
  assert(rv.SaveToFile());
  RoadmapView again;
  assert(again.LoadForWorkspace(root.string()));
  assert(again.FindFeature("b")->status == FeatureStatus::IN_PROGRESS);
}
REGISTER_TEST(test_roadmap_save_does_not_overwrite_changes_on_disk);

// A workspace without a roadmap starts empty, not with the last one's.
void test_roadmap_new_workspace_starts_empty()
{
  std::filesystem::path a = TestTempDir("roadmap_ws_a");
  std::filesystem::path b = TestTempDir("roadmap_ws_b");
  _WriteText(a / ".redactor" / "roadmap.toml", "[[feature]]\nid = \"a\"\ntitle = \"A\"\n");

  RoadmapView rv;
  assert(rv.LoadForWorkspace(a.string()));
  assert(rv.doc.features.size() == 1);
  assert(!rv.LoadForWorkspace(b.string()));
  assert(rv.doc.features.empty() && !rv.load_failed && rv.last_error.empty());
  assert(rv.SaveToFile());
  assert(_ReadText(a / ".redactor" / "roadmap.toml").find("id = \"a\"") != std::string::npos);
}
REGISTER_TEST(test_roadmap_new_workspace_starts_empty);

void test_roadmap_toml_round_trip_and_error_lines()
{
  RoadmapView rv;
  rv.doc.title = "Quotes \" and \\ backslash";
  RoadmapFeature &f = rv.AddFeature("Tab\there");
  f.description = "Line one\nLine two \"quoted\"";
  f.tags = {"a,b", "c]d"};
  std::string once = rv.SerializeToml();

  RoadmapView back;
  assert(back.ParseToml(once));
  assert(back.doc.title == rv.doc.title);
  assert(back.doc.features.size() == 1);
  assert(back.doc.features[0].title == "Tab\there");
  assert(back.doc.features[0].description == f.description);
  assert(back.doc.features[0].tags == f.tags);
  assert(back.SerializeToml() == once);

  // The line of an error after a multi-line array is still its own.
  std::string err;
  RoadmapView bad;
  assert(!bad.ParseToml("[[feature]]\ntags = [\n  \"x\",\n  \"y\",\n]\noops\n", &err));
  assert(err.rfind("Line 6:", 0) == 0);
}
REGISTER_TEST(test_roadmap_toml_round_trip_and_error_lines);
