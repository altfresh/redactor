#include "RoadmapView.hpp"
#include "Basics/FS.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <span>

namespace
{

std::string Trim(std::string_view sv)
{
  size_t start = 0;
  while (start < sv.size() && std::isspace((unsigned char)sv[start])) {
    start++;
  }
  size_t end = sv.size();
  while (end > start && std::isspace((unsigned char)sv[end - 1])) {
    end--;
  }
  return std::string(sv.substr(start, end - start));
}

std::string ToLowerAscii(std::string_view sv)
{
  std::string out(sv);
  for (char &c : out) {
    c = (char)std::tolower((unsigned char)c);
  }
  return out;
}

bool ContainsCaseInsensitive(std::string_view haystack, std::string_view lower_needle)
{
  if (lower_needle.empty()) return true;
  if (lower_needle.size() > haystack.size()) return false;
  size_t limit = haystack.size() - lower_needle.size();
  for (size_t i = 0; i <= limit; i++) {
    size_t j = 0;
    while (j < lower_needle.size() &&
           (char)std::tolower((unsigned char)haystack[i + j]) == lower_needle[j]) {
      j++;
    }
    if (j == lower_needle.size()) return true;
  }
  return false;
}

std::string EscapeTomlString(std::string_view sv)
{
  std::string sb;
  for (char c : sv) {
    switch (c) {
    case '\\': sb += "\\\\"; break;
    case '"':  sb += "\\\""; break;
    case '\n': sb += "\\n"; break;
    case '\r': sb += "\\r"; break;
    case '\t': sb += "\\t"; break;
    default:   sb += (char)c; break;
    }
  }
  return sb;
}

bool ParseQuotedString(std::string_view raw, size_t &pos, std::string &out, std::string *err)
{
  while (pos < raw.size() && std::isspace((unsigned char)raw[pos])) pos++;
  if (pos >= raw.size() || (raw[pos] != '"' && raw[pos] != '\'')) {
    if (err) *err = "Expected quoted string";
    return false;
  }
  char quote = raw[pos++];
  std::string sb;
  while (pos < raw.size()) {
    char c = raw[pos++];
    if (c == quote) {
      out = std::move(sb);
      return true;
    }
    if (quote == '"' && c == '\\') {
      if (pos >= raw.size()) {
        if (err) *err = "Unterminated escape in string";
        return false;
      }
      char esc = raw[pos++];
      switch (esc) {
      case '"':  sb += '"'; break;
      case '\\': sb += '\\'; break;
      case 'n':  sb += '\n'; break;
      case 'r':  sb += '\r'; break;
      case 't':  sb += '\t'; break;
      default:   sb += (char)esc; break;
      }
    } else {
      sb += (char)c;
    }
  }
  if (err) *err = "Unterminated string literal";
  return false;
}

bool ParseStringArray(std::string_view raw, size_t &pos, std::vector<std::string> &out, std::string *err)
{
  while (pos < raw.size() && std::isspace((unsigned char)raw[pos])) pos++;
  if (pos >= raw.size() || raw[pos] != '[') {
    if (err) *err = "Expected '[' starting array";
    return false;
  }
  pos++; // skip '['
  out.clear();

  while (pos < raw.size()) {
    // Skip whitespace and comments inside array
    while (pos < raw.size()) {
      if (std::isspace((unsigned char)raw[pos]) || raw[pos] == ',') {
        pos++;
      } else if (raw[pos] == '#') {
        while (pos < raw.size() && raw[pos] != '\n') pos++;
      } else {
        break;
      }
    }
    if (pos >= raw.size()) {
      if (err) *err = "Unterminated array";
      return false;
    }
    if (raw[pos] == ']') {
      pos++;
      return true;
    }
    std::string item;
    if (!ParseQuotedString(raw, pos, item, err)) {
      return false;
    }
    out.push_back(std::move(item));
  }
  if (err) *err = "Unterminated array";
  return false;
}

std::string SlugifyId(std::string_view prefix, std::string_view title)
{
  std::string sb;
  sb += prefix;
  bool last_dash = true;
  size_t count = 0;
  for (char c : title) {
    if (std::isalnum((unsigned char)c)) {
      sb += (char)std::tolower((unsigned char)c);
      last_dash = false;
      count++;
      if (count >= 24) break;
    } else if (!last_dash) {
      sb += '-';
      last_dash = true;
    }
  }
  std::string res = std::move(sb);
  while (!res.empty() && res.back() == '-') {
    res.pop_back();
  }
  if (res == prefix || res.empty()) {
    res = std::string(prefix) + "item";
  }
  return res;
}

} // namespace

SourceLink SourceLink::Parse(std::string_view raw)
{
  std::string trimmed = Trim(raw);
  SourceLink link;
  if (trimmed.empty()) return link;

  // Find last ':' that is not a Windows drive letter (e.g. "C:\...")
  size_t colon = trimmed.rfind(':');
  if (colon != std::string::npos && colon > 1) {
    std::string_view line_part(trimmed.data() + colon + 1, trimmed.size() - colon - 1);
    int parsed_line = 0;
    auto [ptr, ec] = std::from_chars(line_part.data(), line_part.data() + line_part.size(), parsed_line);
    if (ec == std::errc() && ptr == line_part.data() + line_part.size() && parsed_line > 0) {
      link.file = trimmed.substr(0, colon);
      link.line = parsed_line;
      return link;
    }
  }
  link.file = std::move(trimmed);
  link.line = 1;
  return link;
}

std::string SourceLink::Format() const
{
  if (file.empty()) return "";
  if (line > 0) {
    return file + ":" + std::to_string(line);
  }
  return file;
}

const char *RoadmapView::StatusToString(FeatureStatus status)
{
  switch (status) {
  case FeatureStatus::PLANNED:     return "planned";
  case FeatureStatus::IN_PROGRESS: return "in_progress";
  case FeatureStatus::COMPLETE:    return "complete";
  case FeatureStatus::BLOCKED:     return "blocked";
  }
  return "planned";
}

const char *RoadmapView::StatusDisplayName(FeatureStatus status)
{
  switch (status) {
  case FeatureStatus::PLANNED:     return "Planned";
  case FeatureStatus::IN_PROGRESS: return "In Progress";
  case FeatureStatus::COMPLETE:    return "Complete";
  case FeatureStatus::BLOCKED:     return "Blocked";
  }
  return "Planned";
}

FeatureStatus RoadmapView::StatusFromString(std::string_view str)
{
  std::string lower = ToLowerAscii(Trim(str));
  if (lower == "in_progress" || lower == "in-progress" || lower == "wip" || lower == "active") {
    return FeatureStatus::IN_PROGRESS;
  }
  if (lower == "complete" || lower == "completed" || lower == "done") {
    return FeatureStatus::COMPLETE;
  }
  if (lower == "blocked") {
    return FeatureStatus::BLOCKED;
  }
  return FeatureStatus::PLANNED;
}

FeatureStatus RoadmapView::NextStatus(FeatureStatus status)
{
  switch (status) {
  case FeatureStatus::PLANNED:     return FeatureStatus::IN_PROGRESS;
  case FeatureStatus::IN_PROGRESS: return FeatureStatus::COMPLETE;
  case FeatureStatus::COMPLETE:    return FeatureStatus::BLOCKED;
  case FeatureStatus::BLOCKED:     return FeatureStatus::PLANNED;
  }
  return FeatureStatus::PLANNED;
}

Rgba RoadmapView::StatusColor(FeatureStatus status)
{
  switch (status) {
  case FeatureStatus::PLANNED:     return 0x7AA2F7FF; // Blue
  case FeatureStatus::IN_PROGRESS: return 0xE0AF68FF; // Amber/Gold
  case FeatureStatus::COMPLETE:    return 0x9ECE6AFF; // Green
  case FeatureStatus::BLOCKED:     return 0xF7768EFF; // Red/Coral
  }
  return 0xCCCCCCFF;
}

const char *RoadmapView::PriorityToString(FeaturePriority priority)
{
  switch (priority) {
  case FeaturePriority::LOW:      return "low";
  case FeaturePriority::MEDIUM:   return "medium";
  case FeaturePriority::HIGH:     return "high";
  case FeaturePriority::CRITICAL: return "critical";
  }
  return "medium";
}

const char *RoadmapView::PriorityDisplayName(FeaturePriority priority)
{
  switch (priority) {
  case FeaturePriority::LOW:      return "Low";
  case FeaturePriority::MEDIUM:   return "Medium";
  case FeaturePriority::HIGH:     return "High";
  case FeaturePriority::CRITICAL: return "Critical";
  }
  return "Medium";
}

FeaturePriority RoadmapView::PriorityFromString(std::string_view str)
{
  std::string lower = ToLowerAscii(Trim(str));
  if (lower == "low") return FeaturePriority::LOW;
  if (lower == "high") return FeaturePriority::HIGH;
  if (lower == "critical" || lower == "urgent" || lower == "blocker") return FeaturePriority::CRITICAL;
  return FeaturePriority::MEDIUM;
}

FeaturePriority RoadmapView::NextPriority(FeaturePriority priority)
{
  switch (priority) {
  case FeaturePriority::LOW:      return FeaturePriority::MEDIUM;
  case FeaturePriority::MEDIUM:   return FeaturePriority::HIGH;
  case FeaturePriority::HIGH:     return FeaturePriority::CRITICAL;
  case FeaturePriority::CRITICAL: return FeaturePriority::LOW;
  }
  return FeaturePriority::MEDIUM;
}

Rgba RoadmapView::PriorityColor(FeaturePriority priority)
{
  switch (priority) {
  case FeaturePriority::LOW:      return 0x888888FF; // Muted Grey
  case FeaturePriority::MEDIUM:   return 0x7DCFFFFF; // Cyan
  case FeaturePriority::HIGH:     return 0xFF9E64FF; // Orange
  case FeaturePriority::CRITICAL: return 0xF7768EFF; // Red
  }
  return 0xCCCCCCFF;
}

bool RoadmapView::ParseToml(std::string_view content, std::string *out_error)
{
  RoadmapDocument parsed;
  enum class Section { ROOT, MILESTONE, FEATURE };
  Section current_section = Section::ROOT;

  size_t pos = 0;
  int line_num = 1;

  auto skip_ws_and_comments = [&]() {
    while (pos < content.size()) {
      char c = content[pos];
      if (c == '\n') {
        line_num++;
        pos++;
      } else if (std::isspace((unsigned char)c)) {
        pos++;
      } else if (c == '#') {
        while (pos < content.size() && content[pos] != '\n') pos++;
      } else {
        break;
      }
    }
  };

  while (pos < content.size()) {
    skip_ws_and_comments();
    if (pos >= content.size()) break;

    // Table header: [[milestone]] or [[feature]] or [section]
    if (content[pos] == '[') {
      bool is_array_table = (pos + 1 < content.size() && content[pos + 1] == '[');
      pos += is_array_table ? 2 : 1;

      size_t name_start = pos;
      while (pos < content.size() && content[pos] != ']' && content[pos] != '\n') {
        pos++;
      }
      std::string section_name = ToLowerAscii(Trim(content.substr(name_start, pos - name_start)));

      if (is_array_table) {
        if (pos + 1 >= content.size() || content[pos] != ']' || content[pos + 1] != ']') {
          if (out_error) *out_error = "Line " + std::to_string(line_num) + ": expected ']]'";
          last_error = out_error ? *out_error : "Invalid table header";
          return false;
        }
        pos += 2;
      } else {
        if (pos >= content.size() || content[pos] != ']') {
          if (out_error) *out_error = "Line " + std::to_string(line_num) + ": expected ']'";
          last_error = out_error ? *out_error : "Invalid table header";
          return false;
        }
        pos += 1;
      }

      if (section_name == "milestone" || section_name == "milestones") {
        parsed.milestones.push_back(RoadmapMilestone{});
        current_section = Section::MILESTONE;
      } else if (section_name == "feature" || section_name == "features") {
        parsed.features.push_back(RoadmapFeature{});
        current_section = Section::FEATURE;
      } else {
        current_section = Section::ROOT;
      }
      continue;
    }

    // Parse key = value
    size_t key_start = pos;
    while (pos < content.size() && content[pos] != '=' && content[pos] != '\n') {
      pos++;
    }
    if (pos >= content.size() || content[pos] != '=') {
      if (out_error) *out_error = "Line " + std::to_string(line_num) + ": expected '=' after key";
      last_error = out_error ? *out_error : "Syntax error";
      return false;
    }
    std::string key = ToLowerAscii(Trim(content.substr(key_start, pos - key_start)));
    pos++; // skip '='

    while (pos < content.size() && content[pos] != '\n' && std::isspace((unsigned char)content[pos])) {
      pos++;
    }
    if (pos >= content.size()) {
      if (out_error) *out_error = "Line " + std::to_string(line_num) + ": missing value for key '" + key + "'";
      last_error = out_error ? *out_error : "Missing value";
      return false;
    }

    std::string parse_err;
    size_t value_start = pos;
    if (content[pos] == '[') {
      std::vector<std::string> arr;
      if (!ParseStringArray(content, pos, arr, &parse_err)) {
        if (out_error) *out_error = "Line " + std::to_string(line_num) + ": " + parse_err;
        last_error = out_error ? *out_error : parse_err;
        return false;
      }
      if (current_section == Section::FEATURE && !parsed.features.empty()) {
        RoadmapFeature &feat = parsed.features.back();
        if (key == "tags") {
          feat.tags = std::move(arr);
        } else if (key == "depends_on" || key == "dependencies") {
          feat.depends_on = std::move(arr);
        } else if (key == "links" || key == "files") {
          feat.links.clear();
          for (const auto &raw_link : arr) {
            SourceLink sl = SourceLink::Parse(raw_link);
            if (!sl.file.empty()) {
              feat.links.push_back(std::move(sl));
            }
          }
        }
      }
    } else if (content[pos] == '"' || content[pos] == '\'') {
      std::string val;
      if (!ParseQuotedString(content, pos, val, &parse_err)) {
        if (out_error) *out_error = "Line " + std::to_string(line_num) + ": " + parse_err;
        last_error = out_error ? *out_error : parse_err;
        return false;
      }
      if (current_section == Section::ROOT) {
        if (key == "title" || key == "name") parsed.title = std::move(val);
        else if (key == "version") parsed.version = std::move(val);
      } else if (current_section == Section::MILESTONE && !parsed.milestones.empty()) {
        RoadmapMilestone &ms = parsed.milestones.back();
        if (key == "id") ms.id = std::move(val);
        else if (key == "title" || key == "name") ms.title = std::move(val);
        else if (key == "description") ms.description = std::move(val);
        else if (key == "target_date" || key == "date") ms.target_date = std::move(val);
        else if (key == "target_version" || key == "version") ms.target_version = std::move(val);
      } else if (current_section == Section::FEATURE && !parsed.features.empty()) {
        RoadmapFeature &feat = parsed.features.back();
        if (key == "id") feat.id = std::move(val);
        else if (key == "title" || key == "name") feat.title = std::move(val);
        else if (key == "description") feat.description = std::move(val);
        else if (key == "status") feat.status = StatusFromString(val);
        else if (key == "priority") feat.priority = PriorityFromString(val);
        else if (key == "milestone" || key == "milestone_id") feat.milestone_id = std::move(val);
      }
    } else {
      // Bare value (boolean/number/unquoted string until comment or newline)
      size_t val_start = pos;
      while (pos < content.size() && content[pos] != '\n' && content[pos] != '#') {
        pos++;
      }
      std::string val = Trim(content.substr(val_start, pos - val_start));
      if (current_section == Section::FEATURE && !parsed.features.empty()) {
        RoadmapFeature &feat = parsed.features.back();
        if (key == "status") feat.status = StatusFromString(val);
        else if (key == "priority") feat.priority = PriorityFromString(val);
      }
    }
    // An array (or string) can run over several lines.
    line_num += (int)std::count(content.begin() + value_start, content.begin() + pos, '\n');
  }

  // Ensure every milestone and feature has a valid ID
  for (size_t i = 0; i < parsed.milestones.size(); i++) {
    if (parsed.milestones[i].id.empty()) {
      parsed.milestones[i].id = SlugifyId("m-", parsed.milestones[i].title.empty()
                                                  ? std::to_string(i + 1)
                                                  : parsed.milestones[i].title);
    }
  }
  for (size_t i = 0; i < parsed.features.size(); i++) {
    if (parsed.features[i].id.empty()) {
      parsed.features[i].id = SlugifyId("feat-", parsed.features[i].title.empty()
                                                   ? std::to_string(i + 1)
                                                   : parsed.features[i].title);
    }
  }

  doc = std::move(parsed);
  last_error.clear();
  if (!doc.features.empty() && FindFeature(selected_feature_id) == nullptr) {
    selected_feature_id = doc.features.front().id;
  }
  return true;
}

std::string RoadmapView::SerializeToml() const
{
  std::string sb;
  sb += "# Redactor Feature Tracking & Roadmap\n";
  sb += "title = \"";
  sb += EscapeTomlString(doc.title);
  sb += "\"\n";
  sb += "version = \"";
  sb += EscapeTomlString(doc.version);
  sb += "\"\n\n";

  for (const auto &ms : doc.milestones) {
    sb += "[[milestone]]\n";
    sb += "id = \"";
    sb += EscapeTomlString(ms.id);
    sb += "\"\n";
    sb += "title = \"";
    sb += EscapeTomlString(ms.title);
    sb += "\"\n";
    if (!ms.description.empty()) {
      sb += "description = \"";
      sb += EscapeTomlString(ms.description);
      sb += "\"\n";
    }
    if (!ms.target_version.empty()) {
      sb += "target_version = \"";
      sb += EscapeTomlString(ms.target_version);
      sb += "\"\n";
    }
    if (!ms.target_date.empty()) {
      sb += "target_date = \"";
      sb += EscapeTomlString(ms.target_date);
      sb += "\"\n";
    }
    sb += "\n";
  }

  for (const auto &feat : doc.features) {
    sb += "[[feature]]\n";
    sb += "id = \"";
    sb += EscapeTomlString(feat.id);
    sb += "\"\n";
    sb += "title = \"";
    sb += EscapeTomlString(feat.title);
    sb += "\"\n";
    if (!feat.description.empty()) {
      sb += "description = \"";
      sb += EscapeTomlString(feat.description);
      sb += "\"\n";
    }
    sb += "status = \"";
    sb += StatusToString(feat.status);
    sb += "\"\n";
    sb += "priority = \"";
    sb += PriorityToString(feat.priority);
    sb += "\"\n";
    if (!feat.milestone_id.empty()) {
      sb += "milestone = \"";
      sb += EscapeTomlString(feat.milestone_id);
      sb += "\"\n";
    }

    sb += "tags = [";
    for (size_t i = 0; i < feat.tags.size(); i++) {
      if (i > 0) sb += ", ";
      sb += "\"";
      sb += EscapeTomlString(feat.tags[i]);
      sb += "\"";
    }
    sb += "]\n";

    sb += "depends_on = [";
    for (size_t i = 0; i < feat.depends_on.size(); i++) {
      if (i > 0) sb += ", ";
      sb += "\"";
      sb += EscapeTomlString(feat.depends_on[i]);
      sb += "\"";
    }
    sb += "]\n";

    sb += "links = [";
    for (size_t i = 0; i < feat.links.size(); i++) {
      if (i > 0) sb += ", ";
      sb += "\"";
      sb += EscapeTomlString(feat.links[i].Format());
      sb += "\"";
    }
    sb += "]\n\n";
  }

  return sb;
}

std::string RoadmapView::DefaultRoadmapPath(std::string_view root_dir)
{
  std::filesystem::path root = root_dir.empty() ? std::filesystem::path(".") : std::filesystem::path(root_dir);
  return (root / ".redactor" / "roadmap.toml").string();
}

// What's on disk at `path` now, to tell later whether it changed.
static void _StatFile(const std::string &path, bool &exists, std::filesystem::file_time_type &time, std::uintmax_t &size)
{
  std::error_code ec;
  exists = std::filesystem::is_regular_file(path, ec);
  time = exists ? std::filesystem::last_write_time(path, ec) : std::filesystem::file_time_type{};
  size = exists ? std::filesystem::file_size(path, ec) : 0;
}

bool RoadmapView::LoadFromFile(std::string_view path)
{
  loaded_path = std::string(path);
  _StatFile(loaded_path, disk_exists, disk_time, disk_size);
  auto content = FS::ReadRawFileString(path);
  if (!content.has_value()) {
    last_error = "Could not open " + std::string(path);
    loaded = false;
    return false;
  }
  if (!ParseToml(*content, &last_error)) {
    loaded = false;
    return false;
  }
  loaded = true;
  load_failed = false;
  dirty = false;
  return true;
}

bool RoadmapView::ChangedOnDisk() const
{
  if (loaded_path.empty()) return false;
  bool exists;
  std::filesystem::file_time_type time;
  std::uintmax_t size;
  _StatFile(loaded_path, exists, time, size);
  return exists != disk_exists || time != disk_time || size != disk_size;
}

void RoadmapView::ReloadIfChangedOnDisk(U64 now_ms)
{
  if (!loaded || now_ms - last_disk_check_ms < 500) return;
  last_disk_check_ms = now_ms;
  if (ChangedOnDisk()) LoadForWorkspace(workspace_root);
}

bool RoadmapView::SaveToFile(std::string_view path)
{
  std::string target = path.empty() ? loaded_path : std::string(path);
  if (target.empty()) {
    target = DefaultRoadmapPath(workspace_root);
  }
  if (load_failed) {
    last_error = "Not saved: " + target + " has errors. Fix it, then Reload.";
    return false;
  }
  // Written by someone else since we read it: take theirs rather than
  // overwrite it with our older copy plus this change.
  if (target == loaded_path && ChangedOnDisk()) {
    LoadForWorkspace(workspace_root);
    if (!load_failed) last_error = "Not saved: " + target + " changed on disk, so it was reloaded. Make the change again.";
    return false;
  }
  loaded_path = target;

  std::error_code ec;
  std::filesystem::path fs_path(target);
  if (fs_path.has_parent_path()) {
    std::filesystem::create_directories(fs_path.parent_path(), ec);
  }

  std::string serialized = SerializeToml();
  std::span<U8> bytes((U8 *)serialized.data(), serialized.size());
  if (!FS::WriteRawFile(target, bytes)) {
    last_error = "Failed to write " + target;
    return false;
  }
  _StatFile(loaded_path, disk_exists, disk_time, disk_size);
  loaded = true;
  dirty = false;
  last_error.clear();
  return true;
}

bool RoadmapView::LoadForWorkspace(std::string_view root_dir)
{
  workspace_root = root_dir.empty() ? "." : std::string(root_dir);
  std::string default_path = DefaultRoadmapPath(workspace_root);
  if (LoadFromFile(default_path)) {
    return true;
  }
  loaded_path = default_path;
  loaded = true;
  dirty = false;
  if (disk_exists) {
    // There but unreadable or broken: keep what's shown, keep the error, and
    // don't save over it.
    load_failed = true;
    return false;
  }
  // No roadmap yet: start an empty one (not the last workspace's).
  doc = RoadmapDocument{};
  selected_feature_id.clear();
  load_failed = false;
  last_error.clear();
  return false;
}

RefCnt<RoadmapDocument> RoadmapView::GetSnapshot() const
{
  return RefCnt<RoadmapDocument>::Make(doc);
}

MilestoneProgress RoadmapView::ComputeOverallProgress() const
{
  MilestoneProgress prog;
  for (const auto &feat : doc.features) {
    prog.total++;
    switch (feat.status) {
    case FeatureStatus::COMPLETE:    prog.complete++; break;
    case FeatureStatus::IN_PROGRESS: prog.in_progress++; break;
    case FeatureStatus::PLANNED:     prog.planned++; break;
    case FeatureStatus::BLOCKED:     prog.blocked++; break;
    }
  }
  if (prog.total > 0) {
    prog.completion_ratio = (float)prog.complete / (float)prog.total;
    prog.completion_percent = (int)((prog.completion_ratio * 100.0f) + 0.5f);
  }
  return prog;
}

MilestoneProgress RoadmapView::ComputeMilestoneProgress(std::string_view milestone_id) const
{
  MilestoneProgress prog;
  for (const auto &feat : doc.features) {
    if (feat.milestone_id != milestone_id) continue;
    prog.total++;
    switch (feat.status) {
    case FeatureStatus::COMPLETE:    prog.complete++; break;
    case FeatureStatus::IN_PROGRESS: prog.in_progress++; break;
    case FeatureStatus::PLANNED:     prog.planned++; break;
    case FeatureStatus::BLOCKED:     prog.blocked++; break;
    }
  }
  if (prog.total > 0) {
    prog.completion_ratio = (float)prog.complete / (float)prog.total;
    prog.completion_percent = (int)((prog.completion_ratio * 100.0f) + 0.5f);
  }
  return prog;
}

RoadmapFeature *RoadmapView::FindFeature(std::string_view id)
{
  for (auto &feat : doc.features) {
    if (feat.id == id) return &feat;
  }
  return nullptr;
}

const RoadmapFeature *RoadmapView::FindFeature(std::string_view id) const
{
  for (const auto &feat : doc.features) {
    if (feat.id == id) return &feat;
  }
  return nullptr;
}

RoadmapMilestone *RoadmapView::FindMilestone(std::string_view id)
{
  for (auto &ms : doc.milestones) {
    if (ms.id == id) return &ms;
  }
  return nullptr;
}

const RoadmapMilestone *RoadmapView::FindMilestone(std::string_view id) const
{
  for (const auto &ms : doc.milestones) {
    if (ms.id == id) return &ms;
  }
  return nullptr;
}

std::string RoadmapView::GenerateFeatureId(std::string_view title) const
{
  std::string base = SlugifyId("feat-", title);
  if (!FindFeature(base)) return base;
  for (int suffix = 2; suffix < 10000; suffix++) {
    std::string candidate = base + "-" + std::to_string(suffix);
    if (!FindFeature(candidate)) return candidate;
  }
  return base + "-x";
}

std::string RoadmapView::GenerateMilestoneId(std::string_view title) const
{
  std::string base = SlugifyId("m-", title);
  if (!FindMilestone(base)) return base;
  for (int suffix = 2; suffix < 10000; suffix++) {
    std::string candidate = base + "-" + std::to_string(suffix);
    if (!FindMilestone(candidate)) return candidate;
  }
  return base + "-x";
}

RoadmapFeature &RoadmapView::AddFeature(std::string_view title,
                                        std::string_view milestone_id,
                                        FeaturePriority priority,
                                        FeatureStatus status)
{
  RoadmapFeature feat;
  feat.id = GenerateFeatureId(title);
  feat.title = std::string(title);
  feat.milestone_id = std::string(milestone_id);
  feat.priority = priority;
  feat.status = status;
  doc.features.push_back(std::move(feat));
  selected_feature_id = doc.features.back().id;
  dirty = true;
  return doc.features.back();
}

bool RoadmapView::RemoveFeature(std::string_view id)
{
  std::string target_id(id);
  auto it = std::find_if(doc.features.begin(), doc.features.end(),
                         [&](const RoadmapFeature &f) { return f.id == target_id; });
  if (it == doc.features.end()) return false;
  doc.features.erase(it);

  // Clean up references in depends_on of remaining features
  for (auto &feat : doc.features) {
    feat.depends_on.erase(
      std::remove(feat.depends_on.begin(), feat.depends_on.end(), target_id),
      feat.depends_on.end());
  }

  if (selected_feature_id == target_id) {
    selected_feature_id = doc.features.empty() ? "" : doc.features.front().id;
  }
  dirty = true;
  return true;
}

RoadmapMilestone &RoadmapView::AddMilestone(std::string_view title,
                                            std::string_view target_version,
                                            std::string_view target_date,
                                            std::string_view description)
{
  RoadmapMilestone ms;
  ms.id = GenerateMilestoneId(title);
  ms.title = std::string(title);
  ms.target_version = std::string(target_version);
  ms.target_date = std::string(target_date);
  ms.description = std::string(description);
  doc.milestones.push_back(std::move(ms));
  dirty = true;
  return doc.milestones.back();
}

bool RoadmapView::RemoveMilestone(std::string_view id)
{
  std::string target_id(id);
  auto it = std::find_if(doc.milestones.begin(), doc.milestones.end(),
                         [&](const RoadmapMilestone &m) { return m.id == target_id; });
  if (it == doc.milestones.end()) return false;
  doc.milestones.erase(it);

  for (auto &feat : doc.features) {
    if (feat.milestone_id == target_id) {
      feat.milestone_id.clear();
    }
  }
  if (milestone_filter == target_id) {
    milestone_filter.clear();
  }
  dirty = true;
  return true;
}

bool RoadmapView::CycleFeatureStatus(std::string_view id)
{
  RoadmapFeature *feat = FindFeature(id);
  if (!feat) return false;
  feat->status = NextStatus(feat->status);
  dirty = true;
  return true;
}

bool RoadmapView::SetFeatureStatus(std::string_view id, FeatureStatus status)
{
  RoadmapFeature *feat = FindFeature(id);
  if (!feat) return false;
  if (feat->status != status) {
    feat->status = status;
    dirty = true;
  }
  return true;
}

bool RoadmapView::CycleFeaturePriority(std::string_view id)
{
  RoadmapFeature *feat = FindFeature(id);
  if (!feat) return false;
  feat->priority = NextPriority(feat->priority);
  dirty = true;
  return true;
}

bool RoadmapView::SetFeaturePriority(std::string_view id, FeaturePriority priority)
{
  RoadmapFeature *feat = FindFeature(id);
  if (!feat) return false;
  if (feat->priority != priority) {
    feat->priority = priority;
    dirty = true;
  }
  return true;
}

bool RoadmapView::WouldCreateCycle(std::string_view feature_id, std::string_view new_dep_id) const
{
  if (feature_id == new_dep_id) return true;

  // Check if feature_id is reachable starting from new_dep_id
  std::vector<std::string_view> stack;
  std::vector<std::string_view> visited;
  stack.push_back(new_dep_id);

  while (!stack.empty()) {
    std::string_view curr = stack.back();
    stack.pop_back();
    if (curr == feature_id) return true;

    if (std::find(visited.begin(), visited.end(), curr) != visited.end()) continue;
    visited.push_back(curr);

    const RoadmapFeature *f = FindFeature(curr);
    if (!f) continue;
    for (const auto &dep : f->depends_on) {
      stack.push_back(dep);
    }
  }
  return false;
}

bool RoadmapView::HasDependencyCycle() const
{
  // 0 = unvisited, 1 = visiting, 2 = visited
  std::vector<int> state(doc.features.size(), 0);

  auto index_of = [&](std::string_view id) -> int {
    for (size_t i = 0; i < doc.features.size(); i++) {
      if (doc.features[i].id == id) return (int)i;
    }
    return -1;
  };

  auto dfs = [&](auto &self, int u) -> bool {
    state[u] = 1;
    for (const auto &dep_id : doc.features[u].depends_on) {
      int v = index_of(dep_id);
      if (v < 0) continue;
      if (state[v] == 1) return true;
      if (state[v] == 0 && self(self, v)) return true;
    }
    state[u] = 2;
    return false;
  };

  for (size_t i = 0; i < doc.features.size(); i++) {
    if (state[i] == 0 && dfs(dfs, (int)i)) {
      return true;
    }
  }
  return false;
}

bool RoadmapView::AddDependency(std::string_view feature_id, std::string_view depends_on_id)
{
  if (feature_id == depends_on_id) return false;
  RoadmapFeature *feat = FindFeature(feature_id);
  const RoadmapFeature *dep = FindFeature(depends_on_id);
  if (!feat || !dep) return false;

  if (std::find(feat->depends_on.begin(), feat->depends_on.end(), depends_on_id) != feat->depends_on.end()) {
    return false;
  }
  if (WouldCreateCycle(feature_id, depends_on_id)) {
    return false;
  }
  feat->depends_on.emplace_back(depends_on_id);
  dirty = true;
  return true;
}

bool RoadmapView::RemoveDependency(std::string_view feature_id, std::string_view depends_on_id)
{
  RoadmapFeature *feat = FindFeature(feature_id);
  if (!feat) return false;
  auto it = std::find(feat->depends_on.begin(), feat->depends_on.end(), depends_on_id);
  if (it == feat->depends_on.end()) return false;
  feat->depends_on.erase(it);
  dirty = true;
  return true;
}

bool RoadmapView::AddSourceLink(std::string_view feature_id, std::string_view file, int line)
{
  RoadmapFeature *feat = FindFeature(feature_id);
  if (!feat || file.empty()) return false;
  SourceLink link{std::string(file), std::max(1, line)};
  if (std::find(feat->links.begin(), feat->links.end(), link) != feat->links.end()) {
    return false;
  }
  feat->links.push_back(std::move(link));
  dirty = true;
  return true;
}

bool RoadmapView::RemoveSourceLink(std::string_view feature_id, size_t link_index)
{
  RoadmapFeature *feat = FindFeature(feature_id);
  if (!feat || link_index >= feat->links.size()) return false;
  feat->links.erase(feat->links.begin() + (ptrdiff_t)link_index);
  dirty = true;
  return true;
}

bool RoadmapView::AddTag(std::string_view feature_id, std::string_view tag)
{
  std::string trimmed = Trim(tag);
  if (trimmed.empty()) return false;
  RoadmapFeature *feat = FindFeature(feature_id);
  if (!feat) return false;
  if (std::find(feat->tags.begin(), feat->tags.end(), trimmed) != feat->tags.end()) {
    return false;
  }
  feat->tags.push_back(std::move(trimmed));
  dirty = true;
  return true;
}

bool RoadmapView::RemoveTag(std::string_view feature_id, std::string_view tag)
{
  RoadmapFeature *feat = FindFeature(feature_id);
  if (!feat) return false;
  auto it = std::find(feat->tags.begin(), feat->tags.end(), tag);
  if (it == feat->tags.end()) return false;
  feat->tags.erase(it);
  dirty = true;
  return true;
}

std::vector<std::string> RoadmapView::GetUnmetDependencies(std::string_view feature_id) const
{
  std::vector<std::string> unmet;
  const RoadmapFeature *feat = FindFeature(feature_id);
  if (!feat) return unmet;
  for (const auto &dep_id : feat->depends_on) {
    const RoadmapFeature *dep = FindFeature(dep_id);
    if (!dep || dep->status != FeatureStatus::COMPLETE) {
      unmet.push_back(dep_id);
    }
  }
  return unmet;
}

bool RoadmapView::HasUnmetDependencies(std::string_view feature_id) const
{
  const RoadmapFeature *feat = FindFeature(feature_id);
  if (!feat) return false;
  for (const auto &dep_id : feat->depends_on) {
    const RoadmapFeature *dep = FindFeature(dep_id);
    if (!dep || dep->status != FeatureStatus::COMPLETE) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> RoadmapView::GetDependents(std::string_view feature_id) const
{
  std::vector<std::string> dependents;
  for (const auto &feat : doc.features) {
    if (std::find(feat.depends_on.begin(), feat.depends_on.end(), feature_id) != feat.depends_on.end()) {
      dependents.push_back(feat.id);
    }
  }
  return dependents;
}

std::vector<int> RoadmapView::GetFilteredFeatureIndices() const
{
  std::vector<int> indices;
  std::string lower_query = ToLowerAscii(Trim(filter_input.buf));

  for (size_t i = 0; i < doc.features.size(); i++) {
    const RoadmapFeature &feat = doc.features[i];

    if (status_filter.has_value() && feat.status != *status_filter) continue;
    if (priority_filter.has_value() && feat.priority != *priority_filter) continue;

    if (!milestone_filter.empty()) {
      if (milestone_filter == "__unassigned__") {
        if (!feat.milestone_id.empty()) continue;
      } else if (feat.milestone_id != milestone_filter) {
        continue;
      }
    }

    if (!tag_filter.empty()) {
      if (std::find(feat.tags.begin(), feat.tags.end(), tag_filter) == feat.tags.end()) {
        continue;
      }
    }

    if (!lower_query.empty()) {
      bool matched = ContainsCaseInsensitive(feat.id, lower_query) ||
                     ContainsCaseInsensitive(feat.title, lower_query) ||
                     ContainsCaseInsensitive(feat.description, lower_query) ||
                     ContainsCaseInsensitive(feat.milestone_id, lower_query);
      if (!matched) {
        for (const auto &t : feat.tags) {
          if (ContainsCaseInsensitive(t, lower_query)) {
            matched = true;
            break;
          }
        }
      }
      if (!matched) {
        for (const auto &l : feat.links) {
          if (ContainsCaseInsensitive(l.file, lower_query)) {
            matched = true;
            break;
          }
        }
      }
      if (!matched) continue;
    }

    indices.push_back((int)i);
  }
  return indices;
}

std::vector<std::string> RoadmapView::GetAllTags() const
{
  std::vector<std::string> tags;
  for (const auto &feat : doc.features) {
    for (const auto &t : feat.tags) {
      if (std::find(tags.begin(), tags.end(), t) == tags.end()) {
        tags.push_back(t);
      }
    }
  }
  std::sort(tags.begin(), tags.end());
  return tags;
}

void RoadmapView::ClearFilters()
{
  filter_input.buf.clear();
  filter_input.cursor = 0;
  status_filter = std::nullopt;
  priority_filter = std::nullopt;
  milestone_filter.clear();
  tag_filter.clear();
}

bool RoadmapView::HasFocusedInput() const
{
  return filter_input.focused ||
         new_feature_input.focused ||
         new_milestone_title_input.focused ||
         new_milestone_version_input.focused ||
         new_milestone_date_input.focused ||
         new_tag_input.focused ||
         new_link_input.focused;
}

void RoadmapView::UnfocusAllInputs()
{
  filter_input.focused = false;
  new_feature_input.focused = false;
  new_milestone_title_input.focused = false;
  new_milestone_version_input.focused = false;
  new_milestone_date_input.focused = false;
  new_tag_input.focused = false;
  new_link_input.focused = false;
}

bool RoadmapView::HandleInputEvent(SDL_Event &event)
{
  TextInput *inputs[] = {
    &filter_input,
    &new_feature_input,
    &new_milestone_title_input,
    &new_milestone_version_input,
    &new_milestone_date_input,
    &new_tag_input,
    &new_link_input,
  };
  for (TextInput *inp : inputs) {
    if (inp->focused) {
      if (inp->HandleEvent(event)) {
        return true;
      }
      if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
        inp->focused = false;
        return true;
      }
    }
  }
  return false;
}
