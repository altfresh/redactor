// The cloud server's request layer: JSON-RPC text frames and binary frames,
// as an authenticated client sends them, against a real workspace on disk.
//
// The oracle is the file system, not the code's own checks: a fixture puts a
// secret file and a decoy folder outside the workspace and symlinks into the
// workspace that point at them. After every input the outside must be
// unchanged and no answer may contain the secret. Methods that start
// processes (git.*, lsp.*, dap.*, term.*) are skipped: the fuzzer would spawn
// shells and servers. Their parameter parsing is a later target.
#include "Redactor/RedactorServer.hpp"
#include "cJSON.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

// Fixed so the dictionary can name absolute paths into it.
static const fs::path kBase = "/tmp/redactor_fuzz_fixture";
static const char kSecret[] = "SECRET-OUTSIDE-7f3a9c";

static void Put(const fs::path &p, const std::string &text)
{
  std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

static void ResetWorkspace()
{
  fs::remove_all(kBase / "ws");
  fs::create_directories(kBase / "ws" / "sub");
  Put(kBase / "ws" / "a.txt", "inside");
  Put(kBase / "ws" / "sub" / "b.txt", "inside too");
  // What a malicious repository could contain: links that point out.
  fs::create_directory_symlink(kBase / "outside", kBase / "ws" / "out");
  fs::create_symlink(kBase / "outside" / "secret.txt", kBase / "ws" / "secret_link");
  fs::create_symlink(kBase / "outside" / "new.txt", kBase / "ws" / "dangling");
  fs::create_symlink("../../outside", kBase / "ws" / "sub" / "up");
}

// Everything outside the workspace, as names and contents.
static std::string Snapshot()
{
  std::string out;
  for (auto &e : fs::recursive_directory_iterator(kBase)) {
    fs::path rel = fs::relative(e.path(), kBase);
    if (*rel.begin() == "ws") continue;
    out += rel.string() + "\n";
    if (e.is_regular_file()) {
      std::ifstream f(e.path(), std::ios::binary);
      out += std::string(std::istreambuf_iterator<char>(f), {}) + "\n";
    }
  }
  return out;
}

static bool Spawns(const cJSON *req)
{
  const cJSON *m = cJSON_GetObjectItemCaseSensitive(req, "method");
  if (!cJSON_IsString(m)) return false;
  std::string method = m->valuestring;
  for (const char *p : {"git.", "lsp.", "dap.", "term."}) {
    if (method.rfind(p, 0) == 0) return true;
  }
  return false;
}

static RedactorServer *g_srv;
static std::string g_outside;

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
  fs::remove_all(kBase);
  fs::create_directories(kBase / "outside");
  fs::create_directories(kBase / "ws2");  // a sibling whose name starts like the workspace
  Put(kBase / "outside" / "secret.txt", kSecret);
  Put(kBase / "ws2" / "decoy.txt", "decoy");
  ResetWorkspace();
  g_outside = Snapshot();
  g_srv = new RedactorServer();
  g_srv->workspace_dir = (kBase / "ws").string();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
  static unsigned runs = 0;
  if (++runs % 2000 == 0) ResetWorkspace();
  if (size < 1) return 0;

  std::string payload((const char *)data + 1, size - 1);
  std::string answer;
  if (data[0] & 1) {
    answer = g_srv->HandleBinary(payload);
  } else {
    cJSON *parsed = cJSON_ParseWithLength(payload.data(), payload.size());
    bool skip = false;
    if (cJSON_IsArray(parsed)) {
      const cJSON *item;
      cJSON_ArrayForEach(item, parsed) skip = skip || Spawns(item);
    } else if (parsed) {
      skip = Spawns(parsed);
    }
    cJSON_Delete(parsed);
    if (skip) return 0;
    answer = g_srv->HandleJsonRpc(payload, "fuzz");
  }

  // The secret, raw or as base64 (fs.readFile answers in base64).
  if (answer.find(kSecret) != std::string::npos || answer.find("U0VDUkVULU9VVFNJREUt") != std::string::npos) {
    __builtin_trap();
  }
  if (Snapshot() != g_outside) __builtin_trap();
  return 0;
}
