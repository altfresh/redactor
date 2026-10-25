#include "test_common.hpp"
#include "Acp/AcpClient.hpp"
#include "Acp/UsageHistory.hpp"
#include <cassert>
#include <cmath>
#include <filesystem>

static UsageRecord _UsageRec(const char *session, const char *date, U64 in, U64 out, double cost = 0)
{
  UsageRecord r;
  r.session = session;
  r.agent = "agent";
  r.date = date;
  r.input_tokens = in;
  r.output_tokens = out;
  if (cost > 0) {
    r.cost = cost;
    r.currency = "USD";
  }
  return r;
}

void test_usage_history_aggregation()
{
  assert(UsageHistory::DayNumber("1970-01-01") == 0);
  assert(UsageHistory::DayNumber("2026-03-01") - UsageHistory::DayNumber("2026-02-28") == 1);
  assert(UsageHistory::DayNumber("garbage") < 0);

  UsageHistory history;
  history.Add(_UsageRec("a", "2026-10-15", 100, 10, 0.5));
  history.Add(_UsageRec("a", "2026-10-15", 50, 5, 0.25)); // same session + day: merged
  history.Add(_UsageRec("b", "2026-10-15", 1, 1));
  history.Add(_UsageRec("a", "2026-10-10", 1000, 0, 1.0));
  history.Add(_UsageRec("c", "2026-09-20", 7000, 0, 2.0));
  history.Add(_UsageRec("d", "2026-06-01", 9, 9, 9.0));
  assert(history.records.size() == 5);

  UsageTotals today = history.Since("2026-10-15", 1);
  assert(today.sessions == 2 && today.input_tokens == 151 && today.output_tokens == 16);
  assert(std::fabs(today.cost - 0.75) < 1e-9 && today.currency == "USD");
  UsageTotals week = history.Since("2026-10-15", 7);
  assert(week.sessions == 3 && week.input_tokens == 1151);
  UsageTotals month = history.Since("2026-10-15", 30);
  assert(month.sessions == 4 && month.input_tokens == 8151 && std::fabs(month.cost - 3.75) < 1e-9);

  // Prune drops what is 90 or more days old.
  history.Prune("2026-10-15");
  assert(history.records.size() == 4);
  assert(std::fabs(history.SessionCost("a") - 1.75) < 1e-9);
  assert(std::fabs(history.SessionCost("c") - 2.0) < 1e-9);
  assert(history.SessionCost("unknown") == 0);

  // Other currencies are flagged, not mixed in.
  UsageRecord eur = _UsageRec("e", "2026-10-15", 1, 1, 4.0);
  eur.currency = "EUR";
  history.Add(eur);
  UsageTotals mixed = history.Since("2026-10-15", 1);
  assert(mixed.mixed_currency && std::fabs(mixed.cost - 0.75) < 1e-9);

  // Round trip through JSON; junk entries are skipped.
  UsageHistory back = UsageHistory::FromJson(history.ToJson());
  assert(back.records.size() == history.records.size());
  assert(back.Since("2026-10-15", 30).input_tokens == history.Since("2026-10-15", 30).input_tokens);
  assert(UsageHistory::FromJson("not json").records.empty());
  assert(UsageHistory::FromJson(R"([{"session":"x","date":"bad"},{"date":"2026-10-15"}])").records.empty());
}

void test_usage_history_file_and_resume()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor_usage_history";
  fs::remove_all(dir);
  std::string path = (dir / "sub" / "agent_usage.json").string();
  assert(UsageHistory::Load(path).records.empty()); // missing file

  {
    AcpClient client({}, "/work");
    client.usage_history_path = path;
    client.session_id = "s1";
    client.agent_name = "fake";
    client.usage.input_tokens = 100;
    client.usage.output_tokens = 20;
    client.usage.cost = 0.5;
    client.usage.currency = "USD";
    client.RecordUsage("2026-10-15");
    assert(client.usage_history.records.size() == 1); // the drawing copy follows the file
    client.RecordUsage("2026-10-15"); // nothing new: nothing added
    client.usage.input_tokens = 160;  // a second turn
    client.usage.cost = 0.8;
    client.RecordUsage("2026-10-15");
  }
  UsageHistory history = UsageHistory::Load(path);
  assert(history.records.size() == 1);
  assert(history.records[0].session == "s1" && history.records[0].agent == "fake");
  assert(history.records[0].input_tokens == 160 && history.records[0].output_tokens == 20);
  assert(std::fabs(history.records[0].cost - 0.8) < 1e-9);
  assert(!fs::exists(path + ".tmp"));

  {
    // The app restarts and resumes s1 the same day: cumulative cost 1.0 (0.8 prior + 0.2 new spend)
    // should not double-count prior 0.8 spend.
    AcpClient client({}, "/work");
    client.usage_history_path = path;
    client.session_id = "s1";
    client.usage.currency = "USD";
    client.usage.cost = 1.0;
    client.usage.input_tokens = 40;
    client.RecordUsage("2026-10-15");
    // Another day is another record for the same session.
    client.usage.input_tokens = 50;
    client.usage.cost = 1.25;
    client.RecordUsage("2026-10-16");
  }
  history = UsageHistory::Load(path);
  assert(history.records.size() == 2);
  assert(history.Since("2026-10-15", 1).input_tokens == 200);
  assert(std::fabs(history.records[0].cost - 1.0) < 1e-9);
  assert(history.Since("2026-10-16", 2).input_tokens == 210);
  assert(std::fabs(history.SessionCost("s1") - 1.25) < 1e-9);

  // LoadSession initializes saved baseline from history
  {
    AcpClient loader({}, "/work");
    loader.usage_history_path = path;
    loader.can_load_sessions = true;
    loader.state = AcpState::READY;
    loader.usage_history = UsageHistory::Load(path);
    assert(loader.LoadSession("s1"));
    assert(std::fabs(loader.usage.saved.cost - 1.25) < 1e-9);
  }

  // No path or no session: nothing is written.
  AcpClient quiet({}, "/work");
  quiet.session_id = "s2";
  quiet.usage.input_tokens = 5;
  quiet.RecordUsage("2026-10-15");
  assert(UsageHistory::Load(path).records.size() == 2);
  fs::remove_all(dir);
}

REGISTER_TEST(test_usage_history_aggregation);
REGISTER_TEST(test_usage_history_file_and_resume);
