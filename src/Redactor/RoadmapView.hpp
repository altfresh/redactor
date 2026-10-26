#pragma once

#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "UI/TextInput.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

enum class FeatureStatus
{
  PLANNED,
  IN_PROGRESS,
  COMPLETE,
  BLOCKED
};

enum class FeaturePriority
{
  LOW,
  MEDIUM,
  HIGH,
  CRITICAL
};

enum class RoadmapLayoutMode
{
  BY_MILESTONE,
  KANBAN,
  LIST
};

struct SourceLink
{
  std::string file;
  int line = 1; // 1-based line number

  static SourceLink Parse(std::string_view raw);
  std::string Format() const;

  bool operator==(const SourceLink &other) const
  {
    return file == other.file && line == other.line;
  }
};

struct RoadmapMilestone
{
  std::string id;
  std::string title;
  std::string description;
  std::string target_date;
  std::string target_version;
};

struct RoadmapFeature
{
  std::string id;
  std::string title;
  std::string description;
  FeatureStatus status = FeatureStatus::PLANNED;
  FeaturePriority priority = FeaturePriority::MEDIUM;
  std::string milestone_id;
  std::vector<std::string> tags;
  std::vector<std::string> depends_on;
  std::vector<SourceLink> links;
};

struct MilestoneProgress
{
  int total = 0;
  int complete = 0;
  int in_progress = 0;
  int planned = 0;
  int blocked = 0;
  float completion_ratio = 0.0f;
  int completion_percent = 0;
};

struct RoadmapDocument
{
  std::string title = "Project Roadmap";
  std::string version = "1.0.0";
  std::vector<RoadmapMilestone> milestones;
  std::vector<RoadmapFeature> features;
};

struct RoadmapView
{
  RoadmapDocument doc;
  std::string loaded_path;
  std::string workspace_root;
  bool loaded = false;
  bool dirty = false;
  std::string last_error;
  // The file is there but couldn't be read or parsed. Saving would replace
  // it with what's shown, so saves are refused until it loads.
  bool load_failed = false;
  // `loaded_path` as last loaded or saved. Saving over a file that changed
  // since (edited by hand, or by another window) would lose those edits.
  bool disk_exists = false;
  std::filesystem::file_time_type disk_time{};
  std::uintmax_t disk_size = 0;
  U64 last_disk_check_ms = 0;

  // Selection & Layout state
  std::string selected_feature_id;
  RoadmapLayoutMode layout_mode = RoadmapLayoutMode::BY_MILESTONE;
  bool show_new_milestone_form = false;

  // Filter & Search state
  TextInput filter_input;
  std::optional<FeatureStatus> status_filter;
  std::optional<FeaturePriority> priority_filter;
  std::string milestone_filter; // "" = all, "__unassigned__" = unassigned, else milestone id
  std::string tag_filter;       // "" = all, else tag name

  // Creation & Inspector inputs
  TextInput new_feature_input;
  TextInput new_milestone_title_input;
  TextInput new_milestone_version_input;
  TextInput new_milestone_date_input;
  TextInput new_tag_input;
  TextInput new_link_input;

  // Status & Priority helpers
  static const char *StatusToString(FeatureStatus status);
  static const char *StatusDisplayName(FeatureStatus status);
  static FeatureStatus StatusFromString(std::string_view str);
  static FeatureStatus NextStatus(FeatureStatus status);
  static Rgba StatusColor(FeatureStatus status);

  static const char *PriorityToString(FeaturePriority priority);
  static const char *PriorityDisplayName(FeaturePriority priority);
  static FeaturePriority PriorityFromString(std::string_view str);
  static FeaturePriority NextPriority(FeaturePriority priority);
  static Rgba PriorityColor(FeaturePriority priority);

  // Serialization & Persistence
  bool ParseToml(std::string_view content, std::string *out_error = nullptr);
  std::string SerializeToml() const;
  bool LoadFromFile(std::string_view path);
  bool SaveToFile(std::string_view path = "");
  bool LoadForWorkspace(std::string_view root_dir);
  static std::string DefaultRoadmapPath(std::string_view root_dir);
  // Whether `loaded_path` changed on disk since it was last loaded or saved.
  bool ChangedOnDisk() const;
  // Reloads if the file changed on disk; checks at most every half second.
  void ReloadIfChangedOnDisk(U64 now_ms);
  RefCnt<RoadmapDocument> GetSnapshot() const;

  // Progress & Metrics
  MilestoneProgress ComputeOverallProgress() const;
  MilestoneProgress ComputeMilestoneProgress(std::string_view milestone_id) const;

  // Lookup & Mutations
  RoadmapFeature *FindFeature(std::string_view id);
  const RoadmapFeature *FindFeature(std::string_view id) const;
  RoadmapMilestone *FindMilestone(std::string_view id);
  const RoadmapMilestone *FindMilestone(std::string_view id) const;

  std::string GenerateFeatureId(std::string_view title) const;
  std::string GenerateMilestoneId(std::string_view title) const;

  RoadmapFeature &AddFeature(std::string_view title,
                             std::string_view milestone_id = "",
                             FeaturePriority priority = FeaturePriority::MEDIUM,
                             FeatureStatus status = FeatureStatus::PLANNED);
  bool RemoveFeature(std::string_view id);

  RoadmapMilestone &AddMilestone(std::string_view title,
                                 std::string_view target_version = "",
                                 std::string_view target_date = "",
                                 std::string_view description = "");
  bool RemoveMilestone(std::string_view id);

  bool CycleFeatureStatus(std::string_view id);
  bool SetFeatureStatus(std::string_view id, FeatureStatus status);
  bool CycleFeaturePriority(std::string_view id);
  bool SetFeaturePriority(std::string_view id, FeaturePriority priority);

  bool AddDependency(std::string_view feature_id, std::string_view depends_on_id);
  bool RemoveDependency(std::string_view feature_id, std::string_view depends_on_id);

  bool AddSourceLink(std::string_view feature_id, std::string_view file, int line = 1);
  bool RemoveSourceLink(std::string_view feature_id, size_t link_index);

  bool AddTag(std::string_view feature_id, std::string_view tag);
  bool RemoveTag(std::string_view feature_id, std::string_view tag);

  // Dependency Graph Analysis
  std::vector<std::string> GetUnmetDependencies(std::string_view feature_id) const;
  bool HasUnmetDependencies(std::string_view feature_id) const;
  std::vector<std::string> GetDependents(std::string_view feature_id) const;
  bool HasDependencyCycle() const;
  bool WouldCreateCycle(std::string_view feature_id, std::string_view new_dep_id) const;

  // Filtering & Search
  std::vector<int> GetFilteredFeatureIndices() const;
  std::vector<std::string> GetAllTags() const;
  void ClearFilters();

  // Input Focus Helpers
  bool HasFocusedInput() const;
  void UnfocusAllInputs();
  bool HandleInputEvent(SDL_Event &event);
};
