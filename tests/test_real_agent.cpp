#include "test_common.hpp"
#include "Acp/AcpClient.hpp"
#include "Redactor/Config.hpp"
#include "cJSON.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>

// Contract test against the REAL Claude Code ACP adapter. Every other ACP
// check uses a fake agent that encodes our own assumptions; this one finds out
// when the adapter stops behaving the way AcpClient expects (run it before
// bumping the pin in Config::DEFAULT_CLAUDE_ACP_PACKAGE).
//
// Opt-in: it spends a few cents of Haiku and needs network and a `claude`
// login, so unless REDACTOR_REAL_AGENT=1 it only prints a SKIP line and spawns
// nothing. Run it through tests/real_agent.sh, which sets up the environment
// (a scratch npm cache, never the user's ~/.npm).

namespace {

using Clock = std::chrono::steady_clock;

std::string _RealEnv(const char *name, const std::string &fallback = "")
{
  const char *value = getenv(name);
  return value && *value ? value : fallback;
}

// What the agent sent (newest last), for the failure dump, plus the stop
// reasons of the prompts it answered, read independently of AcpClient.
struct RealLog
{
  std::deque<std::string> messages;
  std::vector<std::string> stop_reasons;
  static constexpr size_t KEEP = 60;

  auto Tap(std::string_view body) -> bool
  {
    std::string text(body);
    if (cJSON *json = cJSON_Parse(text.c_str())) {
      cJSON *result = cJSON_GetObjectItemCaseSensitive(json, "result");
      const char *stop = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result, "stopReason"));
      if (stop) this->stop_reasons.push_back(stop);
      cJSON_Delete(json);
    }
    if (text.size() > 1500) text = text.substr(0, 1500) + "...";
    this->messages.push_back(std::move(text));
    if (this->messages.size() > KEEP) this->messages.pop_front();
    return false; // only looking; AcpClient still handles it
  }
};

struct RealAgentRun
{
  std::vector<std::string> args;
  std::string dir;
  RealLog log;
  Box<AcpClient> client;
  int permissions_answered = 0;

  auto Fail(const std::string &why) -> void
  {
    std::cerr << "\n[real-agent] FAILED: " << why << "\n";
    if (this->client) {
      std::cerr << "[real-agent] client state=" << (int)this->client->state << " status=" << this->client->status
                << "\n";
      for (const std::string &error : this->client->new_errors) std::cerr << "[real-agent] error: " << error << "\n";
    }
    std::cerr << "[real-agent] last " << this->log.messages.size() << " messages from the agent:\n";
    for (const std::string &line : this->log.messages) std::cerr << "  < " << line << "\n";
    throw std::runtime_error(why);
  }

  auto Start() -> void
  {
    this->client = Box<AcpClient>::Make(this->args, this->dir);
    this->client->rpc->raw_tap = [this](std::string_view body) { return this->log.Tap(body); };
  }

  // Pumps the client, answering permission requests with allow-once, until
  // `done` or the timeout.
  auto Wait(const char *what, double seconds, const std::function<bool()> &done) -> void
  {
    auto deadline = Clock::now() + std::chrono::milliseconds((long)(seconds * 1000));
    for (;;) {
      this->client->Update();
      for (size_t i = this->client->permissions.size(); i-- > 0;) {
        std::string pick;
        for (const AcpPermissionOption &option : this->client->permissions[i].options) {
          if (option.kind == "allow_once") pick = option.id;
        }
        if (pick.empty()) this->Fail("permission request without an allow_once option");
        std::cout << "  permission: " << this->client->permissions[i].title << " -> allow once\n";
        this->client->AnswerPermission(i, pick);
        this->permissions_answered++;
      }
      if (done()) return;
      if (this->client->state == AcpState::FAILED || this->client->state == AcpState::EXITED) {
        this->Fail(std::string("the agent is gone while waiting for ") + what + ": " + this->client->status);
      }
      if (Clock::now() > deadline) this->Fail(std::string("timed out waiting for ") + what);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }

  auto Check(bool condition, const std::string &what) -> void
  {
    if (!condition) this->Fail("expected " + what);
    std::cout << "  ok: " << what << "\n";
  }

  auto ToolCalls() const -> std::vector<const AcpToolCall *>
  {
    std::vector<const AcpToolCall *> calls;
    for (const AcpEntry &entry : this->client->entries) {
      if (entry.kind == AcpEntryKind::TOOL_CALL) calls.push_back(&entry.tool);
    }
    return calls;
  }
};

auto _Lower(std::string text) -> std::string
{
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return text;
}

auto _ReadFile(const std::string &path) -> std::string
{
  std::ifstream in(path);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

} // namespace

void test_real_agent_contract()
{
  if (_RealEnv("REDACTOR_REAL_AGENT") != "1") TestSkip("set REDACTOR_REAL_AGENT=1, run tests/real_agent.sh");
  // The runner points HOME at a scratch dir; the agent needs the real login.
  std::string real_home = _RealEnv("REDACTOR_TEST_REAL_HOME");
  if (!real_home.empty()) setenv("HOME", real_home.c_str(), 1);
  // Safety: never let npx touch the user's shared cache (a test once
  // half-upgraded it). tests/real_agent.sh points it at the build dir.
  std::string npm_cache = _RealEnv("npm_config_cache");
  if (npm_cache.empty() || npm_cache.find("/.npm") != std::string::npos) {
    throw std::runtime_error("refusing to run: npm_config_cache must be a scratch dir (use tests/real_agent.sh)");
  }

  std::string package = _RealEnv("REDACTOR_AGENT_PACKAGE", Config::DEFAULT_CLAUDE_ACP_PACKAGE);
  std::string root = _RealEnv("REDACTOR_REAL_AGENT_DIR", "real-agent");
  std::filesystem::create_directories(root);
  std::string project_template = std::filesystem::absolute(root).string() + "/project-XXXXXX";
  if (!mkdtemp(project_template.data())) throw std::runtime_error("mkdtemp failed");

  RealAgentRun run;
  run.args = {"npx", "-y", package};
  run.dir = project_template;
  std::cout << "\n[real-agent] " << package << " in " << run.dir << " (npm cache " << npm_cache << ")\n";
  auto t0 = Clock::now();
  auto elapsed = [&] { return std::chrono::duration<double>(Clock::now() - t0).count(); };
  auto step = [&](const char *name) { std::cout << "[real-agent] " << name << " (t=" << (int)elapsed() << "s)\n"; };

  step("initialize + session/new");
  run.Start();
  // The first run downloads the package.
  run.Wait("session/new", 180, [&] { return run.client->state == AcpState::READY; });
  AcpClient &client = *run.client;
  std::cout << "  agent: " << client.agent_name << " " << client.agent_version << ", session " << client.session_id
            << "\n  loadSession=" << client.can_load_sessions << " listSessions=" << client.can_list_sessions
            << " images=" << client.can_send_images << " embeddedContext=" << client.can_embed_context << "\n";
  for (const AcpConfigOption &option : client.config_options) {
    std::cout << "  config option " << option.id << " (" << option.category << ") = " << option.value << " of "
              << option.options.size() << "\n";
  }
  run.Check(!client.session_id.empty(), "a session id");

  step("pick the cheapest model");
  if (AcpConfigOption *model = client.FindConfigOption("model")) {
    size_t index = model - client.config_options.data();
    std::string haiku;
    for (const AcpSelectOption &option : model->options) {
      if (_Lower(option.value + " " + option.name).find("haiku") != std::string::npos) haiku = option.value;
    }
    if (haiku.empty()) {
      std::cout << "  no Haiku among the models; keeping " << model->value << "\n";
    } else {
      client.SetConfigOption(index, haiku);
      run.Wait("the model change", 30, [&] { return client.pending_changes.empty(); });
      model = client.FindConfigOption("model");
      run.Check(model && model->value == haiku, "model set to " + haiku);
    }
  } else {
    std::cout << "  no model option offered\n";
  }

  step("prompt: create hello.txt");
  const std::string first_prompt = "Create a file hello.txt containing exactly: hi";
  run.Check(client.SendPrompt(first_prompt), "prompt accepted");
  run.Wait("the first turn to end", 120, [&] { return client.state == AcpState::READY; });
  std::string hello = _ReadFile(run.dir + "/hello.txt");
  std::cout << "  hello.txt: \"" << hello << "\"\n";
  std::string trimmed = hello;
  while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r')) trimmed.pop_back();
  run.Check(trimmed == "hi", "hello.txt contains exactly \"hi\"");
  bool completed = false;
  for (const AcpToolCall *call : run.ToolCalls()) {
    std::cout << "  tool_call " << call->kind << " [" << call->status << "] " << call->title << "\n";
    if (call->status == "completed") completed = true;
  }
  run.Check(completed, "a tool_call with status completed");
  std::cout << "  usage: context " << client.usage.context_used << "/" << client.usage.context_size << " in/out "
            << client.usage.input_tokens << "/" << client.usage.output_tokens << " cost " << client.usage.cost << " "
            << client.usage.currency << "\n";
  run.Check(client.usage.Any(), "a usage update");
  run.Check(!run.log.stop_reasons.empty() && run.log.stop_reasons.back() == "end_turn",
            "the first turn stopped with end_turn");
  std::cout << "  permission requests answered: " << run.permissions_answered << "\n";

  step("prompt: slow command, then cancel");
  // The adapter blocks a bare `sleep 30` and the model then moves it to the
  // background (the turn ends with the command still running), so ask for a
  // loop in the foreground. Tool calls never reach in_progress here (pending,
  // then completed), so "running" means not finished yet.
  run.Check(client.SendPrompt("Run this exact bash command in the foreground, without run_in_background, and wait "
                              "for it: for i in $(seq 1 30); do sleep 1; done"),
            "prompt accepted");
  run.Wait("the slow command to start", 90, [&] {
    for (const AcpToolCall *call : run.ToolCalls()) {
      if (call->kind == "execute" && !call->command.empty() && call->status != "completed" &&
          call->status != "failed") {
        std::cout << "  running: " << call->command << " [" << call->status << "]\n";
        return true;
      }
    }
    if (client.state == AcpState::READY) run.Fail("the turn ended without a running foreground command");
    return false;
  });
  auto cancel_at = Clock::now();
  client.Cancel();
  run.Wait("the cancelled turn to end", 30, [&] { return client.state == AcpState::READY; });
  double cancel_seconds = std::chrono::duration<double>(Clock::now() - cancel_at).count();
  std::cout << "  turn ended " << cancel_seconds << "s after session/cancel\n";
  run.Check(!run.log.stop_reasons.empty() && run.log.stop_reasons.back() == "cancelled",
            "stopReason cancelled (got " + (run.log.stop_reasons.empty() ? "none" : run.log.stop_reasons.back()) + ")");

  std::string session_id = client.session_id;
  if (!client.can_load_sessions) {
    step("session/load: not supported by this agent, skipped");
  } else {
    step("session/load in a fresh client");
    RealAgentRun second;
    second.args = run.args;
    second.dir = run.dir;
    second.Start();
    try {
      second.Wait("the second client's session", 90, [&] { return second.client->state == AcpState::READY; });
      second.Check(second.client->LoadSession(session_id), "LoadSession accepted");
      second.Wait("the replay to finish", 60, [&] { return second.client->state == AcpState::READY; });
      bool found = false;
      size_t users = 0;
      for (const AcpEntry &entry : second.client->entries) {
        if (entry.kind == AcpEntryKind::USER) users++;
        if (entry.kind == AcpEntryKind::USER && entry.text.find("hello.txt") != std::string::npos) found = true;
      }
      std::cout << "  replayed " << second.client->entries.size() << " entries, " << users << " user prompts\n";
      second.Check(found, "the replayed transcript has our first prompt");
    } catch (...) {
      run.log = second.log;
      throw;
    }
  }
  std::cout << "[real-agent] all steps passed in " << (int)elapsed() << "s\n";
}

REGISTER_TEST(test_real_agent_contract);
