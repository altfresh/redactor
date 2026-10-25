#include "UmkaRunner.hpp"
#include "SqliteHostApi.hpp"

UmkaRunner::~UmkaRunner()
{
  SqliteHostApi::CleanupRunner(this);
  if (umka) {
    // umkaFree() segfaults if umkaCompile() was never called at all (a
    // failed compile is fine — only *skipping* it is not), so guarantee
    // it ran at least once, discarding the result, for any runner that
    // was abandoned after Init() without ever reaching Compile().
    if (!compile_attempted) umkaCompile(umka);
    umkaFree(umka);
  }
}

bool UmkaRunner::Init(const std::string &file_name, const std::string &source)
{
  umka = umkaAlloc();
  if (!umka) {
    last_error = "umkaAlloc failed";
    return false;
  }

  bool ok = umkaInit(
    umka, file_name.c_str(), source.c_str(),
    /*stackSize=*/1024 * 1024, /*reserved=*/nullptr,
    /*argc=*/0, /*argv=*/nullptr,
    // Plugins run sandboxed: no real filesystem access and no loading of
    // native "UMI" libraries. The only way a script can reach the outside
    // world is through functions we explicitly bind with AddFunc.
    /*fileSystemEnabled=*/false, /*implLibsEnabled=*/false,
    /*warningCallback=*/nullptr);

  if (!ok) last_error = "umkaInit failed";
  return ok;
}

bool UmkaRunner::AddModule(const std::string &module_file_name, const std::string &module_source)
{
  if (!umka) return false;
  return umkaAddModule(umka, module_file_name.c_str(), module_source.c_str());
}

bool UmkaRunner::AddFunc(const std::string &name, UmkaExternFunc fn)
{
  if (!umka) return false;
  return umkaAddFunc(umka, name.c_str(), fn);
}

bool UmkaRunner::Compile()
{
  if (!umka) return false;

  compile_attempted = true;
  compiled = umkaCompile(umka);
  if (!compiled) {
    UmkaError *err = umkaGetError(umka);
    if (err && err->msg) {
      last_error = std::string(err->fileName ? err->fileName : "") +
                   " (" + std::to_string(err->line) + "): " + err->msg;
    } else {
      last_error = "compile error";
    }
  }
  return compiled;
}

bool UmkaRunner::CallEntry(const std::string &fn_name)
{
  if (!umka || !compiled) {
    last_error = "script not compiled";
    return false;
  }

  UmkaFuncContext ctx = {};
  if (!umkaGetFunc(umka, nullptr, fn_name.c_str(), &ctx)) {
    last_error = "function not found: " + fn_name;
    return false;
  }

  int rc = umkaCall(umka, &ctx);
  if (rc != 0) {
    UmkaError *err = umkaGetError(umka);
    last_error = (err && err->msg) ? err->msg : "runtime error";
    return false;
  }
  return true;
}

bool UmkaRunner::HasEntry(const std::string &fn_name) const
{
  if (!umka || !compiled) return false;
  UmkaFuncContext ctx = {};
  return umkaGetFunc(umka, nullptr, fn_name.c_str(), &ctx);
}

bool UmkaRunner::CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args)
{
  std::vector<UmkaArg> converted;
  for (const std::string &arg : args) converted.push_back(UmkaArg::Str(arg));
  return CallEntryWithArgs(fn_name, converted);
}

bool UmkaRunner::CallEntryWithArgs(const std::string &fn_name, const std::vector<UmkaArg> &args)
{
  if (!umka || !compiled) {
    last_error = "script not compiled";
    return false;
  }

  UmkaFuncContext ctx = {};
  if (!umkaGetFunc(umka, nullptr, fn_name.c_str(), &ctx)) {
    last_error = "function not found: " + fn_name;
    return false;
  }

  // Reject an arity mismatch before writing anything: umkaGetParam
  // bounds-checks against the callee's real signature, so this also
  // catches a wrong-typed-but-same-count signature landing in the wrong
  // slot count only incidentally — it's an arity check, not a type
  // check, but it's enough to stop a plugin's mistyped callback from
  // corrupting adjacent stack slots.
  if (umkaGetParam(ctx.params, (int)args.size()) != nullptr) {
    last_error = "function '" + fn_name + "' takes more than " + std::to_string(args.size()) + " parameter(s)";
    return false;
  }
  if (!args.empty() && umkaGetParam(ctx.params, (int)args.size() - 1) == nullptr) {
    last_error = "function '" + fn_name + "' takes fewer than " + std::to_string(args.size()) + " parameter(s)";
    return false;
  }

  for (size_t i = 0; i < args.size(); i++) {
    UmkaStackSlot *slot = umkaGetParam(ctx.params, (int)i);
    if (args[i].is_int) slot->intVal = args[i].i;
    else slot->ptrVal = umkaMakeStr(umka, args[i].s.c_str());
  }

  int rc = umkaCall(umka, &ctx);
  if (rc != 0) {
    UmkaError *err = umkaGetError(umka);
    last_error = (err && err->msg) ? err->msg : "runtime error";
    return false;
  }
  return true;
}

bool UmkaRunner::IsAlive() const
{
  return umka && umkaAlive(umka);
}
