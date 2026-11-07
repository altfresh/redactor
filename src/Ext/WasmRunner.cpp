#include "WasmRunner.hpp"
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "Notify.hpp"
#include "ScriptHost.hpp"
#include "TextEngine/Buffer.hpp"
#include "UI/DeclarativeUi.hpp"
#include <algorithm>
#include <cstring>

static m3ApiRawFunction(wasm_env_log)
{
  (void)_ctx;
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(const uint8_t *, ptr);
  m3ApiGetArg(uint32_t, len);

  uint32_t mem_size = 0;
  const uint8_t *mem = m3_GetMemory(runtime, &mem_size, 0);
  if (!mem || (uintptr_t)(ptr - mem) + len > mem_size) {
    m3ApiReturn(1);
  }

  std::string msg((const char *)ptr, len);
  Doctor::LogInfo("[WASM] %s", msg.c_str());

  m3ApiReturn(0);
}

// The host imports a plugin can call (module "redactor"), and the WASI subset
// (module "wasi_snapshot_preview1") that C, Rust and Zig programs need to start.
// Editing goes through the same host calls as the Lua and Umka editor modules:
// the active editor of the command that is running.
//
// Strings cross as (pointer, length) into the guest's memory. A text read takes
// a buffer and a capacity and returns the full length, so the guest can ask
// again with a bigger buffer.

// The guest memory [ptr, ptr + len), or nullptr when it isn't all inside the
// module's memory.
static uint8_t *GuestMemory(IM3Runtime runtime, uint32_t ptr, uint32_t len)
{
  uint32_t mem_size = 0;
  uint8_t *mem = m3_GetMemory(runtime, &mem_size, 0);
  if (!mem || (uint64_t)ptr + len > mem_size) return nullptr;
  return mem + ptr;
}

// A string from guest memory; false when it isn't all inside the module's memory.
static bool WasmString(IM3Runtime runtime, uint32_t ptr, uint32_t len, std::string &out)
{
  if (len == 0) {
    out.clear();
    return true;
  }
  uint8_t *src = GuestMemory(runtime, ptr, len);
  if (!src) return false;
  out.assign((const char *)src, len);
  return true;
}

// The plugin a runtime belongs to: its userdata is the WasmPlugin (see LoadPlugin).
static WasmPlugin &PluginOf(IM3Runtime runtime)
{
  return *static_cast<WasmPlugin *>(m3_GetUserData(runtime));
}

static const std::string &WasmPluginName(IM3Runtime runtime)
{
  return PluginOf(runtime).name;
}

// The gate every import behind a capability goes through: the manifest must have declared it
// (`permissions = ["editor"]`, `["ui"]`). A refused call does nothing, returns its failure
// value (-1 for a read or a constructor, 0 for an edit or a link, nothing for a void import)
// and says why in the log.
static bool WasmAllowed(IM3Runtime runtime, Capability cap, const char *import_name)
{
  WasmPlugin &plugin = PluginOf(runtime);
  if (plugin.capabilities.Has(cap)) return true;
  Doctor::LogError("WASM plugin '%s' called %s but its manifest doesn't declare permissions = [\"%s\"]; the call was denied",
      plugin.name.c_str(), import_name, CapabilityName(cap));
  return false;
}

#define WASM_REQUIRE(cap, import_name, failure_value) \
  do { if (!WasmAllowed(runtime, cap, import_name)) m3ApiReturn(failure_value); } while (0)
#define WASM_REQUIRE_VOID(cap, import_name) \
  do { if (!WasmAllowed(runtime, cap, import_name)) m3ApiSuccess(); } while (0)

static m3ApiRawFunction(wasm_editor_get_line_count)
{
  m3ApiReturnType(int32_t);
  (void)runtime;
  (void)_ctx;
  WASM_REQUIRE(Capability::EDITOR, "editor_get_line_count", -1);
  Buffer *buf = ScriptHost::GetActiveBuffer();
  m3ApiReturn(buf ? (int32_t)buf->lines.size() : 0);
}

// editor_get_text(ptr, cap) -> the whole text's length; cap bytes of it are written.
static m3ApiRawFunction(wasm_editor_get_text)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  WASM_REQUIRE(Capability::EDITOR, "editor_get_text", -1);
  m3ApiGetArg(uint32_t, ptr);
  m3ApiGetArg(uint32_t, cap);
  Buffer *buf = ScriptHost::GetActiveBuffer();
  std::string text = buf ? buf->GetRange(buf->GetWholeRange()) : "";
  uint32_t n = std::min<uint32_t>(cap, (uint32_t)text.size());
  if (n > 0) {
    uint8_t *dst = GuestMemory(runtime, ptr, n);
    if (!dst) m3ApiReturn(-1);
    memcpy(dst, text.data(), n);
  }
  m3ApiReturn((int32_t)text.size());
}

// editor_get_line(line, ptr, cap) -> the line's length, or -1 if there is no such line.
static m3ApiRawFunction(wasm_editor_get_line)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  WASM_REQUIRE(Capability::EDITOR, "editor_get_line", -1);
  m3ApiGetArg(int32_t, line);
  m3ApiGetArg(uint32_t, ptr);
  m3ApiGetArg(uint32_t, cap);
  Buffer *buf = ScriptHost::GetActiveBuffer();
  if (!buf || line < 0 || line >= (int32_t)buf->lines.size()) m3ApiReturn(-1);
  const std::string &text = buf->lines[line].data;
  uint32_t n = std::min<uint32_t>(cap, (uint32_t)text.size());
  if (n > 0) {
    uint8_t *dst = GuestMemory(runtime, ptr, n);
    if (!dst) m3ApiReturn(-1);
    memcpy(dst, text.data(), n);
  }
  m3ApiReturn((int32_t)text.size());
}

// editor_insert_text(line, col, ptr, len) -> 1 if inserted, 0 if there is no editor.
static m3ApiRawFunction(wasm_editor_insert_text)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  WASM_REQUIRE(Capability::EDITOR, "editor_insert_text", 0);
  m3ApiGetArg(int32_t, line);
  m3ApiGetArg(int32_t, col);
  m3ApiGetArg(uint32_t, ptr);
  m3ApiGetArg(uint32_t, len);
  Buffer *buf = ScriptHost::GetActiveBuffer();
  if (!buf) m3ApiReturn(0);
  uint8_t *src = GuestMemory(runtime, ptr, len);
  if (!src && len > 0) m3ApiReturn(0);
  BufferCurs pos{line, col};
  std::string text(len > 0 ? (const char *)src : "", len);
  ScriptHost::ApplyEdits({{pos, pos, text}});
  m3ApiReturn(1);
}

// commands_notify_info(title, title_len, msg, msg_len): an info toast.
static m3ApiRawFunction(wasm_commands_notify_info)
{
  (void)_ctx;
  WASM_REQUIRE_VOID(Capability::UI, "commands_notify_info");
  m3ApiGetArg(uint32_t, title_ptr);
  m3ApiGetArg(uint32_t, title_len);
  m3ApiGetArg(uint32_t, msg_ptr);
  m3ApiGetArg(uint32_t, msg_len);
  uint8_t *title = GuestMemory(runtime, title_ptr, title_len);
  uint8_t *msg = GuestMemory(runtime, msg_ptr, msg_len);
  if ((!title && title_len > 0) || (!msg && msg_len > 0)) m3ApiSuccess();
  std::string title_text(title_len > 0 ? (const char *)title : "", title_len);
  std::string msg_text(msg_len > 0 ? (const char *)msg : "", msg_len);
  Doctor::LogInfo("[WASM] %s: %s", title_text.c_str(), msg_text.c_str());
  ExtNotify::Send(ExtNotify::Level::INFO, title_text, msg_text);
  m3ApiSuccess();
}

static uint32_t WasmReadU32(const uint8_t *at)
{
  uint32_t v = 0;
  memcpy(&v, at, sizeof v);
  return v;
}

// wasi_snapshot_preview1.fd_write(fd, iovs, iovs_len, nwritten) -> errno.
// Standard output and error go to the log; nothing else is supported.
static m3ApiRawFunction(wasi_fd_write)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  m3ApiGetArg(uint32_t, fd);
  m3ApiGetArg(uint32_t, iovs);
  m3ApiGetArg(uint32_t, iovs_len);
  m3ApiGetArg(uint32_t, nwritten);
  const uint32_t kBadf = 8, kFault = 21; // WASI errno values
  uint8_t *table = GuestMemory(runtime, iovs, iovs_len * 8);
  if (!table && iovs_len > 0) m3ApiReturn(kFault);
  std::string out;
  for (uint32_t i = 0; i < iovs_len; i++) {
    uint32_t buf = WasmReadU32(table + i * 8);
    uint32_t len = WasmReadU32(table + i * 8 + 4);
    uint8_t *src = GuestMemory(runtime, buf, len);
    if (!src && len > 0) m3ApiReturn(kFault);
    out.append(len > 0 ? (const char *)src : "", len);
  }
  if (fd != 1 && fd != 2) m3ApiReturn(kBadf);
  if (!out.empty()) Doctor::LogInfo("[WASM %s] %s", fd == 2 ? "stderr" : "stdout", out.c_str());
  uint8_t *written = GuestMemory(runtime, nwritten, 4);
  if (written) {
    uint32_t total = (uint32_t)out.size();
    memcpy(written, &total, sizeof total);
  }
  m3ApiReturn(0);
}

// wasi_snapshot_preview1.proc_exit(code): the plugin's entry returns instead.
static m3ApiRawFunction(wasi_proc_exit)
{
  (void)runtime;
  (void)_ctx;
  m3ApiGetArg(int32_t, code);
  Doctor::LogInfo("[WASM] proc_exit(%d) ignored: plugins return from their entry points", code);
  m3ApiSuccess();
}

// The ui imports build the declarative widgets a panel shows, the way the Umka
// and Lua ui modules do: each widget constructor returns a handle (-1 for bad
// input), addChild copies a child into its parent, and setPanelRoot makes a
// tree the root of the panel being rendered.

static m3ApiRawFunction(wasm_ui_new_text)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_new_text", -1);
  m3ApiGetArg(uint32_t, ptr);
  m3ApiGetArg(uint32_t, len);
  std::string text;
  if (!WasmString(runtime, ptr, len, text)) m3ApiReturn(-1);
  m3ApiReturn(ScriptHost::PushWidget(DeclarativeWidget::Text(text)));
}

static m3ApiRawFunction(wasm_ui_new_markdown)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_new_markdown", -1);
  m3ApiGetArg(uint32_t, ptr);
  m3ApiGetArg(uint32_t, len);
  std::string source;
  if (!WasmString(runtime, ptr, len, source)) m3ApiReturn(-1);
  m3ApiReturn(ScriptHost::PushWidget(DeclarativeWidget::Markdown(source)));
}

static m3ApiRawFunction(wasm_ui_new_button)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_new_button", -1);
  m3ApiGetArg(uint32_t, id_ptr);
  m3ApiGetArg(uint32_t, id_len);
  m3ApiGetArg(uint32_t, label_ptr);
  m3ApiGetArg(uint32_t, label_len);
  std::string id, label;
  if (!WasmString(runtime, id_ptr, id_len, id) || !WasmString(runtime, label_ptr, label_len, label)) {
    m3ApiReturn(-1);
  }
  m3ApiReturn(ScriptHost::PushWidget(DeclarativeWidget::Button(id, label)));
}

static m3ApiRawFunction(wasm_ui_new_column)
{
  m3ApiReturnType(int32_t);
  (void)runtime;
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_new_column", -1);
  m3ApiReturn(ScriptHost::PushWidget(DeclarativeWidget::Column()));
}

static m3ApiRawFunction(wasm_ui_new_row)
{
  m3ApiReturnType(int32_t);
  (void)runtime;
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_new_row", -1);
  m3ApiReturn(ScriptHost::PushWidget(DeclarativeWidget::Row()));
}

// ui_add_child(parent, child) -> 1 if added, 0 for a bad handle.
static m3ApiRawFunction(wasm_ui_add_child)
{
  m3ApiReturnType(int32_t);
  (void)runtime;
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_add_child", 0);
  m3ApiGetArg(int32_t, parent);
  m3ApiGetArg(int32_t, child);
  DeclarativeWidget *p = ScriptHost::GetWidget(parent);
  DeclarativeWidget *c = ScriptHost::GetWidget(child);
  if (!p || !c) m3ApiReturn(0);
  DeclarativeWidget copy = *c;
  p->children.push_back(std::move(copy));
  m3ApiReturn(1);
}

// ui_set_panel_root(handle) -> 1 if it became the root of the panel being rendered.
static m3ApiRawFunction(wasm_ui_set_panel_root)
{
  m3ApiReturnType(int32_t);
  (void)runtime;
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_set_panel_root", 0);
  m3ApiGetArg(int32_t, handle);
  if (!ScriptHost::GetWidget(handle)) m3ApiReturn(0);
  m3ApiReturn(ScriptHost::SetPanelRoot(handle) ? 1 : 0);
}

// ui_show_modal(handle, cb_ptr, cb_len) -> 1 if shown, 0 for a bad handle or no window.
// When a button is clicked, the plugin's export named by cb is called with (id, label).
static m3ApiRawFunction(wasm_ui_show_modal)
{
  m3ApiReturnType(int32_t);
  (void)_ctx;
  WASM_REQUIRE(Capability::UI, "ui_show_modal", 0);
  m3ApiGetArg(int32_t, handle);
  m3ApiGetArg(uint32_t, cb_ptr);
  m3ApiGetArg(uint32_t, cb_len);
  DeclarativeWidget *widget = ScriptHost::GetWidget(handle);
  std::string on_result;
  if (!widget || !WasmString(runtime, cb_ptr, cb_len, on_result)) m3ApiReturn(0);
  m3ApiReturn(ScriptHost::ShowWasmModal(WasmPluginName(runtime), *widget, on_result) ? 1 : 0);
}

// ui_close_modal(): closes the modal on the window, if one is open.
static m3ApiRawFunction(wasm_ui_close_modal)
{
  (void)runtime;
  (void)_ctx;
  WASM_REQUIRE_VOID(Capability::UI, "ui_close_modal");
  ScriptHost::CloseActiveModal();
  m3ApiSuccess();
}

bool WasmRunner::LoadPlugin(const std::string &wasm_path, const std::string &name, CapabilitySet capabilities)
{
  auto file_data = FS::ReadRawFile(wasm_path);
  if (!file_data || file_data->empty()) {
    Doctor::LogError("WasmRunner: failed to read %s", wasm_path.c_str());
    return false;
  }

  auto plugin = Box<WasmPlugin>::Make();
  plugin->name = name;
  plugin->capabilities = capabilities;
  plugin->env.Reset(m3_NewEnvironment());
  if (!plugin->env) {
    Doctor::LogError("WasmRunner: m3_NewEnvironment failed");
    return false;
  }

  // The runtime's userdata is the plugin, for the imports that need its name.
  plugin->runtime.Reset(m3_NewRuntime(plugin->env, 64 * 1024, plugin.get()));
  if (!plugin->runtime) {
    Doctor::LogError("WasmRunner: m3_NewRuntime failed");
    return false;
  }

  Owned<IM3Module, m3_FreeModule> parsed_module;
  M3Result result = m3_ParseModule(plugin->env, parsed_module.Out(),
                                   file_data->data(), file_data->size());
  if (result) {
    Doctor::LogError("WasmRunner: m3_ParseModule: %s", result);
    return false;
  }

  result = m3_LoadModule(plugin->runtime, parsed_module);
  if (result) {
    Doctor::LogError("WasmRunner: m3_LoadModule: %s", result);
    return false;
  }
  plugin->module = parsed_module.Release();

  // Link host functions
  m3_LinkRawFunction(plugin->module, "env", "log", "i(i*)", &wasm_env_log);
  m3_LinkRawFunction(plugin->module, "redactor", "editor_get_line_count", "i()", &wasm_editor_get_line_count);
  m3_LinkRawFunction(plugin->module, "redactor", "editor_get_text", "i(ii)", &wasm_editor_get_text);
  m3_LinkRawFunction(plugin->module, "redactor", "editor_get_line", "i(iii)", &wasm_editor_get_line);
  m3_LinkRawFunction(plugin->module, "redactor", "editor_insert_text", "i(iiii)", &wasm_editor_insert_text);
  m3_LinkRawFunction(plugin->module, "redactor", "commands_notify_info", "v(iiii)", &wasm_commands_notify_info);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_new_text", "i(ii)", &wasm_ui_new_text);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_new_markdown", "i(ii)", &wasm_ui_new_markdown);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_new_button", "i(iiii)", &wasm_ui_new_button);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_new_column", "i()", &wasm_ui_new_column);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_new_row", "i()", &wasm_ui_new_row);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_add_child", "i(ii)", &wasm_ui_add_child);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_set_panel_root", "i(i)", &wasm_ui_set_panel_root);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_show_modal", "i(iii)", &wasm_ui_show_modal);
  m3_LinkRawFunction(plugin->module, "redactor", "ui_close_modal", "v()", &wasm_ui_close_modal);
  m3_LinkRawFunction(plugin->module, "wasi_snapshot_preview1", "fd_write", "i(iiii)", &wasi_fd_write);
  m3_LinkRawFunction(plugin->module, "wasi_snapshot_preview1", "proc_exit", "v(i)", &wasi_proc_exit);

  result = m3_CompileModule(plugin->module);
  if (result) {
    Doctor::LogError("WasmRunner: m3_CompileModule: %s", result);
    return false;
  }

  plugins.push_back(std::move(plugin));
  Doctor::LogInfo("WasmRunner: loaded plugin '%s' from %s", name.c_str(), wasm_path.c_str());
  return true;
}

// The new module is loaded next to the old one, which is dropped only once the new one is
// up: a reload that fails leaves the running version, as it does for script plugins.
bool WasmRunner::ReloadPlugin(const std::string &wasm_path, const std::string &name, CapabilitySet capabilities)
{
  WasmPlugin *old = nullptr;
  for (auto &p : plugins) {
    if (p->name == name) {
      old = p.get();
      break;
    }
  }
  if (!LoadPlugin(wasm_path, name, capabilities)) return false;
  if (old) std::erase_if(plugins, [old](const Box<WasmPlugin> &p) { return p.get() == old; });
  return true;
}

bool WasmRunner::CallFunction(const std::string &plugin_name, const std::string &func_name)
{
  for (auto &p : plugins) {
    if (p->name == plugin_name) {
      IM3Function func = nullptr;
      M3Result result = m3_FindFunction(&func, p->runtime, func_name.c_str());
      if (result || !func) {
        Doctor::LogError("WasmRunner: function '%s' not found in '%s': %s",
                         func_name.c_str(), plugin_name.c_str(),
                         result ? result : "null");
        return false;
      }
      result = m3_CallV(func);
      if (result) {
        Doctor::LogError("WasmRunner: call '%s.%s' failed: %s",
                         plugin_name.c_str(), func_name.c_str(), result);
        return false;
      }
      return true;
    }
  }
  Doctor::LogError("WasmRunner: plugin '%s' not found", plugin_name.c_str());
  return false;
}

static WasmPlugin *FindPlugin(const std::vector<Box<WasmPlugin>> &plugins, const std::string &name)
{
  for (auto &p : plugins) {
    if (p->name == name) return p.get();
  }
  return nullptr;
}

bool WasmRunner::HasFunction(const std::string &plugin_name, const std::string &func_name)
{
  WasmPlugin *p = FindPlugin(plugins, plugin_name);
  IM3Function func = nullptr;
  return p && !m3_FindFunction(&func, p->runtime, func_name.c_str()) && func;
}

// Asks the plugin's `redactor_alloc` export for len bytes. False if the call
// fails or the plugin returns 0 (its way of saying it is out of memory).
static bool WasmAlloc(IM3Function alloc, uint32_t len, uint32_t &ptr)
{
  const void *args[] = {&len};
  if (m3_Call(alloc, 1, args)) return false;
  const void *rets[] = {&ptr};
  return !m3_GetResults(alloc, 1, rets) && (ptr != 0 || len == 0);
}

bool WasmRunner::CallWithStrings(const std::string &plugin_name, const std::string &func_name,
                                 const std::vector<std::string> &args)
{
  WasmPlugin *p = FindPlugin(plugins, plugin_name);
  if (!p) {
    Doctor::LogError("WasmRunner: plugin '%s' not found", plugin_name.c_str());
    return false;
  }
  IM3Function func = nullptr;
  M3Result result = m3_FindFunction(&func, p->runtime, func_name.c_str());
  if (result || !func) {
    Doctor::LogError("WasmRunner: function '%s' not found in '%s': %s",
                     func_name.c_str(), plugin_name.c_str(),
                     result ? result : "null");
    return false;
  }
  IM3Function alloc = nullptr;
  if (m3_FindFunction(&alloc, p->runtime, "redactor_alloc") || !alloc) {
    Doctor::LogError("WasmRunner: '%s' has no redactor_alloc export, so it can't take strings",
                     plugin_name.c_str());
    return false;
  }

  // Each string goes into the plugin's memory and is passed as (pointer, length).
  std::vector<uint32_t> words;
  for (const std::string &s : args) {
    uint32_t len = (uint32_t)s.size();
    uint32_t ptr = 0;
    if (!WasmAlloc(alloc, len, ptr)) {
      Doctor::LogError("WasmRunner: redactor_alloc(%u) failed in '%s'", len, plugin_name.c_str());
      return false;
    }
    if (len > 0) {
      uint8_t *dst = GuestMemory(p->runtime, ptr, len);
      if (!dst) {
        Doctor::LogError("WasmRunner: redactor_alloc returned memory outside '%s'", plugin_name.c_str());
        return false;
      }
      memcpy(dst, s.data(), len);
    }
    words.push_back(ptr);
    words.push_back(len);
  }
  std::vector<const void *> argptrs;
  for (uint32_t &w : words) argptrs.push_back(&w);

  result = m3_Call(func, (uint32_t)argptrs.size(), argptrs.data());
  if (result) {
    Doctor::LogError("WasmRunner: call '%s.%s' failed: %s",
                     plugin_name.c_str(), func_name.c_str(), result);
    return false;
  }
  return true;
}

void WasmRunner::Destroy()
{
  plugins.clear();
}
