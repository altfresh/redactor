#pragma once
#include "Basics/Types.hpp"
#include <ctime>
#include <string>
#include <vector>

// What one agent session used on one day. Kept per user (not per project) so
// "what did I spend today" adds up across every folder and agent.
struct UsageRecord
{
  std::string session; // the agent's session id
  std::string agent;   // agent_name, e.g. "claude-code-acp"
  std::string date;    // local calendar day, "YYYY-MM-DD"
  U64 input_tokens = 0;
  U64 output_tokens = 0;
  U64 cached_tokens = 0;
  U64 thought_tokens = 0;
  double cost = 0;
  std::string currency; // empty: no cost reported
};

// Sums over a span of days.
struct UsageTotals
{
  U64 input_tokens = 0;
  U64 output_tokens = 0;
  U64 cached_tokens = 0;
  U64 thought_tokens = 0;
  double cost = 0;
  std::string currency;        // the first one seen; only its costs are summed
  bool mixed_currency = false; // costs in another currency were left out
  int sessions = 0;

  auto Tokens() const -> U64 { return input_tokens + output_tokens; }
};

struct UsageHistory
{
  static constexpr int KEEP_DAYS = 90;

  std::vector<UsageRecord> records;

  // Adds a session's new usage to its record for that day, or starts one. Adding
  // deltas (not totals) is what keeps a resumed session from counting twice.
  auto Add(const UsageRecord &delta) -> void;
  // Drops what is older than KEEP_DAYS before `today`.
  auto Prune(const std::string &today) -> void;
  // The last `days` days including today (1: today only).
  auto Since(const std::string &today, int days) const -> UsageTotals;
  // Total cost recorded across all days for one session id.
  auto SessionCost(const std::string &session_id) const -> double;

  auto ToJson() const -> std::string;
  static auto FromJson(const std::string &text) -> UsageHistory;

  // Reads / writes the file; a missing or broken file is an empty history.
  static auto Load(const std::string &path) -> UsageHistory;
  auto Save(const std::string &path) const -> bool;

  static auto DateOf(std::time_t when) -> std::string;
  // Days since 1970-01-01 for "YYYY-MM-DD"; -1 when malformed.
  static auto DayNumber(const std::string &date) -> long;
};
