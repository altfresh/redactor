#include "UmkaRunner.hpp"
#include <sstream>
#include <algorithm>

void UmkaRunner::RegisterAPI(const std::string &name, std::function<bool()> fn)
{
  api_bindings[name] = std::move(fn);
}

bool UmkaRunner::LoadScript(const std::string &source)
{
  // Simple parser: finds `fn <name>() { ... }` blocks and extracts
  // function-call-like lines (identifier followed by `()`) from the body.
  std::istringstream stream(source);
  std::string line;
  std::string current_fn;
  bool in_body = false;
  int brace_depth = 0;

  while (std::getline(stream, line)) {
    // Trim leading whitespace
    size_t start = line.find_first_not_of(" \t");
    if (start == std::string::npos) continue;
    std::string trimmed = line.substr(start);

    if (!in_body) {
      // Look for `fn <name>(`
      if (trimmed.rfind("fn ", 0) == 0) {
        size_t paren = trimmed.find('(');
        if (paren != std::string::npos && paren > 3) {
          current_fn = trimmed.substr(3, paren - 3);
          // Trim trailing spaces from name
          while (!current_fn.empty() && current_fn.back() == ' ')
            current_fn.pop_back();

          functions[current_fn] = {};

          // Check if opening brace is on this line
          if (trimmed.find('{') != std::string::npos) {
            in_body = true;
            brace_depth = 1;
          }
        }
      }
    } else {
      // Count braces
      for (char c : trimmed) {
        if (c == '{') brace_depth++;
        else if (c == '}') brace_depth--;
      }

      if (brace_depth <= 0) {
        in_body = false;
        current_fn.clear();
        continue;
      }

      // Extract function calls: lines that look like `identifier()`
      size_t call_paren = trimmed.find("()");
      if (call_paren != std::string::npos && call_paren > 0) {
        // Extract identifier before ()
        size_t id_start = call_paren;
        while (id_start > 0 && (std::isalnum(trimmed[id_start - 1]) || trimmed[id_start - 1] == '_' || trimmed[id_start - 1] == '.'))
          id_start--;
        std::string call_name = trimmed.substr(id_start, call_paren - id_start);
        if (!call_name.empty()) {
          functions[current_fn].push_back(call_name);
        }
      }
    }
  }

  return true;
}

bool UmkaRunner::CallFunction(const std::string &name)
{
  auto it = functions.find(name);
  if (it == functions.end()) return false;

  for (const auto &call : it->second) {
    auto api_it = api_bindings.find(call);
    if (api_it != api_bindings.end() && api_it->second) {
      if (!api_it->second()) return false;
    }
    // Unknown API calls are silently ignored
  }
  return true;
}
