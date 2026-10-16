#include "UsageHistory.hpp"
#include "Basics/FS.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <cstdio>
#include <filesystem>

static auto _UsageNum(cJSON *obj, const char *key) -> U64
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsNumber(item) && item->valuedouble > 0 ? (U64)item->valuedouble : 0;
}

static auto _UsageText(cJSON *obj, const char *key) -> std::string
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

auto UsageHistory::DayNumber(const std::string &date) -> long
{
  int y, m, d;
  char tail;
  if (sscanf(date.c_str(), "%4d-%2d-%2d%c", &y, &m, &d, &tail) != 3 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
  // Days from civil (Howard Hinnant).
  y -= m <= 2;
  long era = (y >= 0 ? y : y - 399) / 400;
  long yoe = y - era * 400;
  long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

auto UsageHistory::DateOf(std::time_t when) -> std::string
{
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &when);
#else
  localtime_r(&when, &local);
#endif
  char buf[16];
  strftime(buf, sizeof buf, "%Y-%m-%d", &local);
  return buf;
}

auto UsageHistory::Add(const UsageRecord &delta) -> void
{
  for (UsageRecord &record : this->records) {
    if (record.session != delta.session || record.date != delta.date) continue;
    record.input_tokens += delta.input_tokens;
    record.output_tokens += delta.output_tokens;
    record.cached_tokens += delta.cached_tokens;
    record.thought_tokens += delta.thought_tokens;
    if (!delta.currency.empty()) {
      record.cost += delta.cost;
      record.currency = delta.currency;
    }
    return;
  }
  this->records.push_back(delta);
}

auto UsageHistory::Prune(const std::string &today) -> void
{
  long now = DayNumber(today);
  if (now < 0) return;
  std::erase_if(this->records, [&](const UsageRecord &r) {
    long day = DayNumber(r.date);
    return day < 0 || day <= now - KEEP_DAYS;
  });
}

auto UsageHistory::Since(const std::string &today, int days) const -> UsageTotals
{
  UsageTotals totals;
  long now = DayNumber(today);
  if (now < 0) return totals;
  for (const UsageRecord &r : this->records) {
    long day = DayNumber(r.date);
    if (day < 0 || day > now || day <= now - days) continue;
    totals.input_tokens += r.input_tokens;
    totals.output_tokens += r.output_tokens;
    totals.cached_tokens += r.cached_tokens;
    totals.thought_tokens += r.thought_tokens;
    totals.sessions++;
    if (r.currency.empty()) continue;
    if (totals.currency.empty()) totals.currency = r.currency;
    if (totals.currency == r.currency) totals.cost += r.cost;
    else totals.mixed_currency = true;
  }
  return totals;
}

auto UsageHistory::SessionCost(const std::string &session_id) const -> double
{
  double total = 0;
  for (const UsageRecord &r : this->records) {
    if (r.session == session_id) total += r.cost;
  }
  return total;
}

auto UsageHistory::ToJson() const -> std::string
{
  JsonWriter writer;
  writer.BeginArray();
  for (const UsageRecord &r : this->records) {
    writer.BeginObject();
      writer.Key("session").String(r.session);
      writer.Key("agent").String(r.agent);
      writer.Key("date").String(r.date);
      writer.Key("input").Number((double)r.input_tokens);
      writer.Key("output").Number((double)r.output_tokens);
      writer.Key("cached").Number((double)r.cached_tokens);
      writer.Key("thought").Number((double)r.thought_tokens);
      if (!r.currency.empty()) {
        writer.Key("cost").Number(r.cost);
        writer.Key("currency").String(r.currency);
      }
    writer.EndObject();
  }
  writer.EndArray();
  return writer.ToString();
}

auto UsageHistory::FromJson(const std::string &text) -> UsageHistory
{
  UsageHistory history;
  cJSON *root = cJSON_Parse(text.c_str());
  cJSON *item;
  cJSON_ArrayForEach(item, root) {
    UsageRecord r;
    r.session = _UsageText(item, "session");
    r.agent = _UsageText(item, "agent");
    r.date = _UsageText(item, "date");
    if (r.session.empty() || DayNumber(r.date) < 0) continue;
    r.input_tokens = _UsageNum(item, "input");
    r.output_tokens = _UsageNum(item, "output");
    r.cached_tokens = _UsageNum(item, "cached");
    r.thought_tokens = _UsageNum(item, "thought");
    r.currency = _UsageText(item, "currency");
    cJSON *cost = cJSON_GetObjectItemCaseSensitive(item, "cost");
    if (!r.currency.empty() && cJSON_IsNumber(cost)) r.cost = cost->valuedouble;
    history.Add(r);
  }
  cJSON_Delete(root);
  return history;
}

auto UsageHistory::Load(const std::string &path) -> UsageHistory
{
  if (path.empty()) return {};
  auto text = FS::ReadRawFileString(path);
  return text ? FromJson(*text) : UsageHistory{};
}

auto UsageHistory::Save(const std::string &path) const -> bool
{
  if (path.empty()) return false;
  std::error_code ec;
  std::filesystem::path target(path);
  std::filesystem::create_directories(target.parent_path(), ec);
  // Write beside it and rename, so a crash can't leave half a file.
  std::string data = this->ToJson();
  std::string temp = path + ".tmp";
  if (!FS::WriteRawFile(temp, {(const U8 *)data.data(), data.size()})) return false;
  std::filesystem::rename(temp, target, ec);
  return !ec;
}
