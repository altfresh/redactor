#pragma once

// What a plugin may ask the host for beyond editing text. One enum, parsed once from the
// manifest's `permissions = [...]` (ParseManifest), and one gate in front of every host:
//
//   - CapabilitySet::Has: the manifest declared it. Every host checks this first, in the
//     same way, whatever language the plugin is in.
//   - ConsentGate: the user agreed (Git, GitHub, tasks, SQLite). Asked at first use, answered
//     for the session. Plugins that ship with the app can be trusted without asking.

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

enum class Capability : uint8_t
{
  GIT,
  GITHUB,
  TASKS,
  SQLITE,
  STORAGE,
  FILES,
  EDITOR, // WASM editor_* imports
  UI,     // WASM ui_* imports and toasts
  COUNT,
};

// The manifest's name for it. Aliases ("process" for tasks, "database" for sqlite) parse to the
// same capability.
inline const char *CapabilityName(Capability cap)
{
  switch (cap) {
  case Capability::GIT: return "git";
  case Capability::GITHUB: return "github";
  case Capability::TASKS: return "tasks";
  case Capability::SQLITE: return "sqlite";
  case Capability::STORAGE: return "storage";
  case Capability::FILES: return "files";
  case Capability::EDITOR: return "editor";
  case Capability::UI: return "ui";
  case Capability::COUNT: break;
  }
  return "";
}

inline std::optional<Capability> ParseCapability(std::string_view name)
{
  for (int i = 0; i < (int)Capability::COUNT; i++) {
    if (name == CapabilityName((Capability)i)) return (Capability)i;
  }
  if (name == "process") return Capability::TASKS;
  if (name == "database") return Capability::SQLITE;
  return std::nullopt;
}

struct CapabilitySet
{
  CapabilitySet() = default;
  CapabilitySet(std::initializer_list<Capability> caps) { for (Capability c : caps) Add(c); }

  void Add(Capability cap) { bits |= 1u << (unsigned)cap; }
  bool Has(Capability cap) const { return (bits >> (unsigned)cap) & 1u; }
  bool Empty() const { return bits == 0; }
  bool operator==(const CapabilitySet &) const = default;

private:
  uint32_t bits = 0;
};

// Whether the user let a plugin use a capability, for this session. A host asks through
// Request(); the app shows its prompt (`ask`) and reports the answer with Answer().
struct ConsentGate
{
  enum class Grant { UNASKED, ASKING, GRANTED, DENIED };

  // Shows "plugin X wants to use <capability>" in `window`. The answer comes back through Answer().
  std::function<void(void *window, const std::string &plugin, Capability cap)> ask;
  // Plugins that ship with the app: granted without asking (they still need the manifest).
  std::set<std::string> trusted;

  Grant GrantOf(const std::string &plugin, Capability cap) const
  {
    if (trusted.contains(plugin)) return Grant::GRANTED;
    for (const Entry &e : entries) {
      if (e.plugin == plugin && e.cap == cap) return e.grant;
    }
    return Grant::UNASKED;
  }

  // The state after this request. UNASKED becomes ASKING and the user is asked (DENIED at once,
  // without `before_asking`, when there is nobody to ask). ASKING and the settled states are
  // returned as they are. `before_asking` runs once the state is ASKING and before the prompt,
  // so a host can park its request first: the prompt may be answered (refused, with no window)
  // before ask() returns.
  Grant Request(void *window, const std::string &plugin, Capability cap,
      const std::function<void()> &before_asking = {})
  {
    Grant now = GrantOf(plugin, cap);
    if (now != Grant::UNASKED) return now;
    if (!ask) return Grant::DENIED;
    Set(plugin, cap, Grant::ASKING);
    if (before_asking) before_asking();
    ask(window, plugin, cap);
    return GrantOf(plugin, cap);
  }

  // The user's answer. Ignored unless the plugin was being asked. True when it was.
  bool Answer(const std::string &plugin, Capability cap, bool granted)
  {
    if (GrantOf(plugin, cap) != Grant::ASKING) return false;
    Set(plugin, cap, granted ? Grant::GRANTED : Grant::DENIED);
    return true;
  }

  // Back to unasked: the window that was asking is gone.
  void Withdraw(const std::string &plugin, Capability cap)
  {
    if (GrantOf(plugin, cap) == Grant::ASKING) Set(plugin, cap, Grant::UNASKED);
  }

private:
  struct Entry
  {
    std::string plugin;
    Capability cap;
    Grant grant;
  };
  std::vector<Entry> entries;

  void Set(const std::string &plugin, Capability cap, Grant grant)
  {
    for (Entry &e : entries) {
      if (e.plugin == plugin && e.cap == cap) {
        e.grant = grant;
        return;
      }
    }
    entries.push_back({plugin, cap, grant});
  }
};
