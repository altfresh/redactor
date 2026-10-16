#include "WasmRunner.hpp"
#include "Basics/FS.hpp"
#include "Basics/Defer.hpp"
#include "Doctor/Doctor.hpp"

WasmPlugin::~WasmPlugin()
{
  if (runtime) m3_FreeRuntime(runtime);
  if (env) m3_FreeEnvironment(env);
}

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

bool WasmRunner::LoadPlugin(const std::string &wasm_path, const std::string &name)
{
  auto file_data = FS::ReadRawFile(wasm_path);
  if (!file_data || file_data->empty()) {
    Doctor::LogError("WasmRunner: failed to read %s", wasm_path.c_str());
    return false;
  }

  auto plugin = Box<WasmPlugin>::Make();
  plugin->name = name;
  plugin->env = m3_NewEnvironment();
  if (!plugin->env) {
    Doctor::LogError("WasmRunner: m3_NewEnvironment failed");
    return false;
  }

  plugin->runtime = m3_NewRuntime(plugin->env, 64 * 1024, nullptr);
  if (!plugin->runtime) {
    Doctor::LogError("WasmRunner: m3_NewRuntime failed");
    return false;
  }

  IM3Module parsed_module = nullptr;
  M3Result result = m3_ParseModule(plugin->env, &parsed_module,
                                   file_data->data(), file_data->size());
  if (result) {
    Doctor::LogError("WasmRunner: m3_ParseModule: %s", result);
    return false;
  }
  Defer free_module([&] {
    if (parsed_module) m3_FreeModule(parsed_module);
  });

  result = m3_LoadModule(plugin->runtime, parsed_module);
  if (result) {
    Doctor::LogError("WasmRunner: m3_LoadModule: %s", result);
    return false;
  }
  // Ownership transferred to runtime; disarm the defer cleanup
  plugin->module = parsed_module;
  parsed_module = nullptr;

  // Link host functions
  m3_LinkRawFunction(plugin->module, "env", "log", "i(i*)", &wasm_env_log);

  result = m3_CompileModule(plugin->module);
  if (result) {
    Doctor::LogError("WasmRunner: m3_CompileModule: %s", result);
    return false;
  }

  plugins.push_back(std::move(plugin));
  Doctor::LogInfo("WasmRunner: loaded plugin '%s' from %s", name.c_str(), wasm_path.c_str());
  return true;
}

bool WasmRunner::ReloadPlugin(const std::string &wasm_path, const std::string &name)
{
  for (auto it = plugins.begin(); it != plugins.end(); ++it) {
    if ((*it)->name == name) {
      plugins.erase(it);
      break;
    }
  }
  return LoadPlugin(wasm_path, name);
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

void WasmRunner::Destroy()
{
  plugins.clear();
}
