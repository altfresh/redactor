#include "LiveCompiler.hpp"
#include "LiveSource.hpp"

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/ASTContext.h>
#include <clang/AST/Attr.h>
#include <clang/AST/Decl.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/ExternalASTSource.h>
#include <clang/AST/GlobalDecl.h>
#include <clang/AST/ODRHash.h>
#include <clang/AST/RecordLayout.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/Mangle.h>
#include <clang/AST/DeclGroup.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/TargetInfo.h>
#include <clang/CodeGen/BackendUtil.h>
#include <clang/CodeGen/ModuleBuilder.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/CompilerInvocation.h>
#include <clang/Frontend/FrontendAction.h>
#include <clang/Frontend/TextDiagnosticPrinter.h>
#include <clang/Frontend/Utils.h>
#include <clang/Lex/Lexer.h>
#include <clang/Lex/PPCallbacks.h>
#include <clang/Lex/Preprocessor.h>
#include <clang/Sema/Sema.h>
#include <clang/Tooling/JSONCompilationDatabase.h>
#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/SmallString.h>
#include <llvm/Demangle/Demangle.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Signals.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/TimeProfiler.h>
#include <llvm/Support/VirtualFileSystem.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <thread>
#include <map>
#include <unordered_set>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/uio.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

double NowMs()
{
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- Messages between the engine and the checkpoints -------------------------

bool WriteAll(int fd, const void *from, UZ size)
{
  const char *at = (const char *)from;
  while (size) {
    ssize_t put = send(fd, at, size, MSG_NOSIGNAL);
    if (put < 0 && errno == EINTR) continue;
    if (put <= 0) return false;
    at += put;
    size -= (UZ)put;
  }
  return true;
}

bool ReadAll(int fd, void *to, UZ size)
{
  char *at = (char *)to;
  while (size) {
    ssize_t got = read(fd, at, size);
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) return false;
    at += got;
    size -= (UZ)got;
  }
  return true;
}

bool SendFd(int socket, int fd, char tag, std::string_view text)
{
  U32 size = (U32)text.size();
  iovec parts[3] = {{&tag, 1}, {&size, sizeof size}, {(void *)text.data(), text.size()}};
  msghdr msg = {};
  msg.msg_iov = parts;
  msg.msg_iovlen = 3;
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
  if (fd >= 0) {
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    cmsghdr *header = CMSG_FIRSTHDR(&msg);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &fd, sizeof fd);
  }
  return sendmsg(socket, &msg, MSG_NOSIGNAL) == (ssize_t)(5 + text.size());
}

// Closes everything inherited but these: an end left open here would keep others waiting for it to close.
void KeepOnly(std::vector<int> keep)
{
  keep.push_back(2);
  std::sort(keep.begin(), keep.end());
  unsigned from = 3;
  for (int fd : keep) {
    if (fd < 3) continue;
    if ((unsigned)fd > from) syscall(SYS_close_range, from, (unsigned)fd - 1, 0);
    from = (unsigned)fd + 1;
  }
  syscall(SYS_close_range, from, ~0u, 0);
}

struct Pack
{
  std::string bytes;
  void Number(U64 value) { bytes.append((const char *)&value, sizeof value); }
  void Real(double value) { bytes.append((const char *)&value, sizeof value); }
  void Text(std::string_view text) { Number(text.size()); bytes.append(text); }
  bool Send(int fd) const
  {
    U64 size = bytes.size();
    return WriteAll(fd, &size, sizeof size) && WriteAll(fd, bytes.data(), bytes.size());
  }
};

struct Unpack
{
  std::string bytes;
  UZ at = 0;
  bool Receive(int fd)
  {
    U64 size = 0;
    if (!ReadAll(fd, &size, sizeof size) || size > (1ull << 31)) return false;
    bytes.resize(size);
    at = 0;
    return ReadAll(fd, bytes.data(), size);
  }
  U64 Number()
  {
    U64 value = 0;
    if (at + sizeof value <= bytes.size()) memcpy(&value, bytes.data() + at, sizeof value);
    at += sizeof value;
    return value;
  }
  double Real()
  {
    double value = 0;
    if (at + sizeof value <= bytes.size()) memcpy(&value, bytes.data() + at, sizeof value);
    at += sizeof value;
    return value;
  }
  std::string Text()
  {
    U64 size = Number();
    if (at > bytes.size() || size > bytes.size() - at) return {};
    std::string text = bytes.substr(at, size);
    at += size;
    return text;
  }
};

void PackTexts(Pack &pack, const FileTexts &texts)
{
  pack.Number(texts.size());
  for (const auto &[path, text] : texts) { pack.Text(path); pack.Text(text); }
}

void PackList(Pack &pack, const std::vector<std::string> &list)
{
  pack.Number(list.size());
  for (const std::string &item : list) pack.Text(item);
}

std::vector<std::string> UnpackList(Unpack &pack)
{
  std::vector<std::string> list;
  U64 count = pack.Number();
  for (U64 i = 0; i < count && pack.at < pack.bytes.size(); i++) list.push_back(pack.Text());
  return list;
}

void PackVariables(Pack &pack, const std::vector<VariableInfo> &variables)
{
  pack.Number(variables.size());
  for (const VariableInfo &v : variables) {
    pack.Text(v.name);
    pack.Text(v.spelled);
    pack.Text(v.init_function);
    for (U64 number : {(U64)v.linkage, v.type, v.size, v.init, v.dynamic_init,
                       (U64)v.constant | (U64)v.is_thread_local << 1 | (U64)v.in_function << 2 | (U64)v.never_used << 3}) pack.Number(number);
  }
}

std::vector<VariableInfo> UnpackVariables(Unpack &pack)
{
  std::vector<VariableInfo> variables;
  U64 count = pack.Number();
  for (U64 i = 0; i < count && pack.at < pack.bytes.size(); i++) {
    VariableInfo v;
    v.name = pack.Text();
    v.spelled = pack.Text();
    v.init_function = pack.Text();
    v.linkage = (LiveLinkage)pack.Number();
    v.type = pack.Number();
    v.size = pack.Number();
    v.init = pack.Number();
    v.dynamic_init = pack.Number();
    U64 flags = pack.Number();
    v.constant = flags & 1;
    v.is_thread_local = flags & 2;
    v.in_function = flags & 4;
    v.never_used = flags & 8;
    variables.push_back(std::move(v));
  }
  return variables;
}

void PackNames(Pack &pack, const UnitSummary &names)
{
  pack.Number(names.lambdas.size());
  for (const LambdaInfo &lambda : names.lambdas) {
    pack.Text(lambda.context);
    pack.Number(lambda.shape);
    pack.Number(lambda.body);
    pack.Text(lambda.id);
    pack.Number(lambda.at_namespace_scope);
  }
  PackVariables(pack, names.statics);
  pack.Number(names.records.size());
  for (const RecordInfo &record : names.records) {
    pack.Text(record.name);
    pack.Number(record.layout);
    pack.Number(record.is_dynamic);
    pack.Number(record.fields.size());
    for (const FieldInfo &field : record.fields) { pack.Text(field.name); pack.Text(field.type); pack.Number(field.offset); }
  }
  pack.Number(names.enums.size());
  for (const EnumInfo &e : names.enums) {
    pack.Text(e.name);
    pack.Number(e.values.size());
    for (const auto &[name, value] : e.values) { pack.Text(name); pack.Number((U64)value); }
  }
  PackList(pack, names.files);
}

void UnpackNames(Unpack &pack, UnitSummary &names)
{
  auto more = [&] { return pack.at < pack.bytes.size(); };
  U64 count = pack.Number();
  for (U64 i = 0; i < count && more(); i++) {
    LambdaInfo lambda;
    lambda.context = pack.Text();
    lambda.shape = pack.Number();
    lambda.body = pack.Number();
    lambda.id = pack.Text();
    lambda.at_namespace_scope = pack.Number();
    names.lambdas.push_back(std::move(lambda));
  }
  names.statics = UnpackVariables(pack);
  count = pack.Number();
  for (U64 i = 0; i < count && more(); i++) {
    RecordInfo record;
    record.name = pack.Text();
    record.layout = pack.Number();
    record.is_dynamic = pack.Number();
    U64 fields = pack.Number();
    for (U64 j = 0; j < fields && more(); j++) {
      FieldInfo field;
      field.name = pack.Text();
      field.type = pack.Text();
      field.offset = pack.Number();
      record.fields.push_back(std::move(field));
    }
    names.records.push_back(std::move(record));
  }
  count = pack.Number();
  for (U64 i = 0; i < count && more(); i++) {
    EnumInfo e;
    e.name = pack.Text();
    U64 values = pack.Number();
    for (U64 j = 0; j < values && more(); j++) {
      std::string name = pack.Text();
      e.values.push_back({std::move(name), (I64)pack.Number()});
    }
    names.enums.push_back(std::move(e));
  }
  names.files = UnpackList(pack);
}

void PackCode(Pack &pack, const UnitSummary &summary)
{
  pack.Number(summary.functions.size());
  for (const FunctionInfo &f : summary.functions) {
    pack.Text(f.name);
    pack.Text(f.alias_of);
    for (U64 number : {(U64)f.linkage, f.type, f.hash, f.loose}) pack.Number(number);
  }
  PackVariables(pack, summary.variables);
  PackList(pack, summary.referenced);
  pack.Number(summary.startup);
}

void UnpackCode(Unpack &pack, UnitSummary &summary)
{
  U64 count = pack.Number();
  for (U64 i = 0; i < count && pack.at < pack.bytes.size(); i++) {
    FunctionInfo f;
    f.name = pack.Text();
    f.alias_of = pack.Text();
    f.linkage = (LiveLinkage)pack.Number();
    f.type = pack.Number();
    f.hash = pack.Number();
    f.loose = pack.Number();
    summary.functions.push_back(std::move(f));
  }
  summary.variables = UnpackVariables(pack);
  summary.referenced = UnpackList(pack);
  summary.startup = pack.Number();
}

// ---- What a compiler process is doing ----------------------------------------

const char *REST_SUFFIX = ".live-rest";
const char *NOT_EMITTED = "\x01the live compiler didn't find every edited function"; // \x01: not the code's fault

struct ProgramSymbols;

struct UnitState
{
  ProgramSymbols *symbols = nullptr;
  int events = -1;
  std::vector<LiveFile> files;
  const FileTexts *texts = nullptr;
  const std::function<bool(std::string_view, bool)> *has_symbol = nullptr;
  std::vector<std::string> line_macros, counter_macros;

  // In a process that compiles an edit:
  bool patching = false;
  int reply = -1;
  SessionRequest request;
  std::unordered_set<std::string> added_symbols, outdated_symbols;
  clang::FileID rest_id;
  bool rest_read = false; // to its end
  std::vector<std::pair<UZ, const clang::FunctionDecl *>> found; // the wanted functions, as parsed
  std::vector<std::string> skipped; // numbers of those that needn't change
  std::vector<const clang::VarDecl *> added_variables; // that came with an added function, by a macro
  std::unordered_set<std::string> names_before; // all that the headers mention, if a macro adds something
  double started = 0;
  PatchTimes times;
  std::string errors;

  // In one that compiles the unit from the start, for both versions, until it splits:
  bool comparing = false;
  bool split = false;
  int after_socket = -1;
  const FileTexts *old_texts = nullptr, *new_texts = nullptr;

  bool HasSymbol(std::string_view name, bool shared) const
  {
    if (patching && !(added_symbols.empty() && outdated_symbols.empty())) {
      std::string key(name);
      if (outdated_symbols.contains(key)) return false;
      if (added_symbols.contains(key)) return true;
    }
    return (*has_symbol)(name, shared);
  }
};

[[noreturn]] void FailPatch(UnitState &state, std::string_view why)
{
  Pack reply;
  reply.Number(0);
  reply.Text(why);
  reply.Send(state.reply);
  _exit(1);
}

struct ErrorSink : clang::DiagnosticConsumer
{
  UnitState &state;
  clang::DiagnosticOptions options;
  llvm::raw_string_ostream out;
  clang::TextDiagnosticPrinter printer;

  explicit ErrorSink(UnitState &unit) : state(unit), out(unit.errors), printer(out, &options)
  {
    options.ShowPresumedLoc = true; // the file as saved, not the piece of it clang read
    options.Retain(); // it's a member here, not one of the reference counted ones
  }
  void BeginSourceFile(const clang::LangOptions &lang, const clang::Preprocessor *pp) override { printer.BeginSourceFile(lang, pp); }
  void EndSourceFile() override { printer.EndSourceFile(); }
  void HandleDiagnostic(clang::DiagnosticsEngine::Level level, const clang::Diagnostic &info) override
  {
    clang::DiagnosticConsumer::HandleDiagnostic(level, info);
    if (level < clang::DiagnosticsEngine::Error) return;
    printer.HandleDiagnostic(level, info);
    out.flush();
  }
};

// Says which definitions the running program has, so that clang takes them for
// external ones: referred to, and neither instantiated nor compiled again.
struct ProgramSymbols : clang::ExternalASTSource
{
  UnitState &state;
  std::unique_ptr<clang::MangleContext> mangler;
  llvm::DenseMap<const clang::Decl *, bool> known;

  ProgramSymbols(UnitState &unit, clang::ASTContext &context) : state(unit), mangler(context.createMangleContext()) {}

  bool HasName(clang::GlobalDecl decl)
  {
    llvm::SmallString<128> name;
    llvm::raw_svector_ostream out(name);
    mangler->mangleName(decl, out);
    // Lambdas get their numbers later, so this could be another one's.
    if (llvm::StringRef(name).contains("$_")) return false;
    return state.HasSymbol({name.data(), name.size()}, true);
  }

  bool HasVTable(const clang::CXXRecordDecl *record)
  {
    llvm::SmallString<128> name;
    llvm::raw_svector_ostream out(name);
    static_cast<clang::ItaniumMangleContext &>(*mangler).mangleCXXVTable(record, out);
    // Lambdas get their numbers later, so this could be another one's.
    if (llvm::StringRef(name).contains("$_")) return false;
    return state.HasSymbol({name.data(), name.size()}, true);
  }

  bool Has(const clang::FunctionDecl *function)
  {
    function = function->getCanonicalDecl();
    // Only what every unit would define alike; a static one may differ, and has no use here.
    if (!function->isExternallyVisible() || function->isTemplated() || !mangler->shouldMangleDeclName(function)) return false;
    auto [entry, fresh] = known.try_emplace(function, false);
    if (!fresh) return entry->second;
    // Without virtual bases the complete variant of a constructor or destructor does what the
    // base one does, and the linker uses that one if it's all there is.
    bool has;
    if (const auto *constructor = llvm::dyn_cast<clang::CXXConstructorDecl>(function)) {
      has = HasName({constructor, clang::Ctor_Base}) && (!constructor->getParent()->getNumVBases() || HasName({constructor, clang::Ctor_Complete}));
    } else if (const auto *destructor = llvm::dyn_cast<clang::CXXDestructorDecl>(function)) {
      has = HasName({destructor, clang::Dtor_Base}) && (!destructor->getParent()->getNumVBases() || HasName({destructor, clang::Dtor_Complete})) &&
            (!destructor->isVirtual() || HasName({destructor, clang::Dtor_Deleting}));
    } else {
      has = HasName(function);
    }
    return known[function] = has;
  }

  ExtKind hasExternalDefinitions(const clang::Decl *decl) override
  {
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(decl);
    return state.patching && !state.request.whole && function && Has(function) ? EK_Always : EK_ReplyHazy;
  }
};

// Drops the definitions the program already has: calls and references go to
// those, which keeps static variables' state and saves compiling them.
void DropKnown(llvm::Module &module, const UnitState &state, std::vector<std::string> &emitted)
{
  for (llvm::Function &function : module) {
    if (function.isDeclaration()) continue;
    // Those that get at a thread_local variable have no entry to redirect, and are the same.
    bool tls = function.getName().starts_with("_ZTW") || function.getName().starts_with("_ZTH");
    if (tls && state.HasSymbol({function.getName().data(), function.getName().size()}, !function.hasLocalLinkage())) {
      function.deleteBody();
      function.setComdat(nullptr);
      continue;
    }
    bool shared = function.isDiscardableIfUnused() && !function.hasLocalLinkage();
    if (shared && state.HasSymbol({function.getName().data(), function.getName().size()}, true)) {
      function.deleteBody();
      function.setComdat(nullptr);
    } else if (!shared && !function.hasLocalLinkage()) {
      emitted.push_back(function.getName().str());
    }
  }
  for (llvm::GlobalVariable &variable : module.globals()) {
    if (variable.isDeclaration() || variable.hasPrivateLinkage() || variable.hasAppendingLinkage()) continue;
    if (!state.HasSymbol({variable.getName().data(), variable.getName().size()}, !variable.hasLocalLinkage())) continue;
    variable.setInitializer(nullptr);
    variable.setComdat(nullptr);
    variable.setLinkage(llvm::GlobalValue::ExternalLinkage);
  }
}

// ---- What the source says about lambdas, variables and types ------------------

U64 HashText(std::string_view text, bool skip_space)
{
  U64 hash = 0xcbf29ce484222325ull;
  for (char c : text) {
    if (skip_space && isspace((unsigned char)c)) continue;
    hash = (hash ^ (U8)c) * 0x100000001b3ull;
  }
  return hash;
}

U64 Mix(U64 a, U64 b) { return (a ^ (b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2))) * 0x100000001b3ull; }

// Whether it is one that says a line, and not only a file or a function.
bool IsLine(const clang::SourceLocExpr *place)
{
  switch (place->getIdentKind()) {
  case clang::SourceLocIdentKind::Line:
  case clang::SourceLocIdentKind::Column:
  case clang::SourceLocIdentKind::SourceLocStruct: return true;
  default: return false;
  }
}

// Whether code gets told what line it's on, by itself or by the defaults of what it calls. What depends on a
// template's parameters may be.
struct PlaceFinder : clang::RecursiveASTVisitor<PlaceFinder>
{
  bool found = false;
  bool shouldVisitImplicitCode() const { return true; } // defaults are
  bool VisitSourceLocExpr(clang::SourceLocExpr *place) { found |= IsLine(place); return !found; }
  bool VisitExpr(clang::Expr *expr) { found |= expr->isInstantiationDependent(); return !found; }
};

// Whether an expression used as a default is a line number, which is then that of where it's used.
bool SaysLine(const clang::Stmt *stmt)
{
  if (!stmt) return false;
  if (const auto *place = llvm::dyn_cast<clang::SourceLocExpr>(stmt)) return IsLine(place);
  if (const auto *argument = llvm::dyn_cast<clang::CXXDefaultArgExpr>(stmt)) return SaysLine(argument->getExpr());
  if (const auto *member = llvm::dyn_cast<clang::DependentScopeDeclRefExpr>(stmt)) return member->getDeclName().getAsString() == "current"; // `T::current()`
  for (const clang::Stmt *child : stmt->children()) {
    if (SaysLine(child)) return true;
  }
  return false;
}

// Whether something declared here gets the line of its caller without the caller saying so. The caller
// needn't name it either: it can be a constructor that converts an argument.
bool TellsCallersLine(const clang::DeclContext *scope)
{
  for (const clang::Decl *decl : scope->decls()) {
    if (const auto *with = llvm::dyn_cast<clang::FriendDecl>(decl); with && with->getFriendDecl()) decl = with->getFriendDecl();
    if (const auto *of = llvm::dyn_cast<clang::TemplateDecl>(decl); of && of->getTemplatedDecl()) decl = of->getTemplatedDecl();
    if (const auto *function = llvm::dyn_cast<clang::FunctionDecl>(decl)) {
      // `source_location::current` itself is always called by name.
      if (function->getDeclName().isIdentifier() && function->getName() == "current") continue;
      for (const clang::ParmVarDecl *parameter : function->parameters()) {
        if (!parameter->hasDefaultArg() || parameter->hasUnparsedDefaultArg()) continue;
        if (SaysLine(parameter->hasUninstantiatedDefaultArg() ? parameter->getUninstantiatedDefaultArg() : parameter->getDefaultArg())) return true;
      }
      continue;
    }
    if (const auto *field = llvm::dyn_cast<clang::FieldDecl>(decl)) {
      if (field->hasInClassInitializer() && SaysLine(field->getInClassInitializer())) return true;
      continue;
    }
    if (!llvm::isa<clang::NamespaceDecl, clang::LinkageSpecDecl, clang::ExportDecl, clang::RecordDecl>(decl)) continue;
    if (TellsCallersLine(llvm::cast<clang::DeclContext>(decl))) return true;
  }
  return false;
}

// Looks for `[[clang::always_inline]] return F();`, in the project's own headers: a library's don't
// know the project's functions.
struct CallInliner : clang::RecursiveASTVisitor<CallInliner>
{
  clang::SourceManager &sources;
  bool found = false;

  explicit CallInliner(clang::SourceManager &manager) : sources(manager) {}
  bool TraverseDecl(clang::Decl *decl)
  {
    if (decl && !llvm::isa<clang::TranslationUnitDecl>(decl) && sources.isInSystemHeader(decl->getLocation())) return true;
    return RecursiveASTVisitor::TraverseDecl(decl);
  }
  bool VisitFunctionDecl(clang::FunctionDecl *function) { found |= function->hasAttr<clang::FlattenAttr>(); return !found; }
  bool VisitAttributedStmt(clang::AttributedStmt *stmt)
  {
    for (const clang::Attr *attribute : stmt->getAttrs()) found |= llvm::isa<clang::AlwaysInlineAttr>(attribute);
    return !found;
  }
};

struct NameCollector : clang::RecursiveASTVisitor<NameCollector>
{
  UnitState &state;
  clang::ASTContext &context;
  clang::SourceManager &sources;
  clang::PrintingPolicy policy;
  UnitSummary &out;
  std::vector<clang::CXXRecordDecl *> lambdas; // as in out.lambdas
  llvm::DenseMap<const clang::CXXRecordDecl *, std::string> lambda_keys;
  std::unordered_map<std::string, int> lambda_counts; // per context
  std::vector<clang::VarDecl *> globals;
  std::vector<const clang::RecordDecl *> local_records;
  llvm::DenseSet<const clang::Decl *> seen;

  NameCollector(UnitState &unit, clang::ASTContext &ast, UnitSummary &summary)
    : state(unit), context(ast), sources(ast.getSourceManager()), policy(ast.getPrintingPolicy()), out(summary)
  {
    policy.AnonymousTagLocations = false; // lines move
    policy.SuppressUnwrittenScope = false;
  }

  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return false; }
  bool shouldWalkTypesOfTypeLocs() const { return false; }

  std::string KeyOf(const clang::FunctionDecl *function)
  {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(function);
    if (method && method->getParent()->isLambda()) {
      std::string key = lambda_keys.lookup(method->getParent());
      if (const auto *arguments = function->getTemplateSpecializationArgs()) {
        llvm::raw_string_ostream text(key);
        clang::printTemplateArgumentList(text, arguments->asArray(), policy);
      }
      return key;
    }
    // A method of a class inside a lambda would be numbered by this mangler as it comes.
    std::string prefix;
    for (const clang::DeclContext *at = function->getParent(); at; at = at->getParent()) {
      const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(at);
      if (record && record->isLambda()) { prefix = lambda_keys.lookup(record) + "::"; break; }
    }
    if (!prefix.empty()) return prefix + function->getQualifiedNameAsString();
    clang::MangleContext &mangler = *state.symbols->mangler;
    if (!mangler.shouldMangleDeclName(function)) return function->getNameAsString();
    llvm::SmallString<128> name;
    llvm::raw_svector_ostream stream(name);
    if (const auto *constructor = llvm::dyn_cast<clang::CXXConstructorDecl>(function)) mangler.mangleName(clang::GlobalDecl(constructor, clang::Ctor_Base), stream);
    else if (const auto *destructor = llvm::dyn_cast<clang::CXXDestructorDecl>(function)) mangler.mangleName(clang::GlobalDecl(destructor, clang::Dtor_Base), stream);
    else mangler.mangleName(clang::GlobalDecl(function), stream);
    return std::string(name.str());
  }

  const clang::FunctionDecl *FunctionAround(const clang::Decl *decl)
  {
    return llvm::dyn_cast_or_null<clang::FunctionDecl>(llvm::dyn_cast_or_null<clang::Decl>(decl->getParentFunctionOrMethod()));
  }

  // What a declaration is in, for its name: the classes with their template arguments, the function by its key.
  std::string Scope(const clang::Decl *decl)
  {
    const clang::DeclContext *in = decl->getDeclContext();
    while (in && (in->isTransparentContext() || !(llvm::isa<clang::FunctionDecl, clang::RecordDecl, clang::NamespaceDecl, clang::TranslationUnitDecl>(in)))) in = in->getParent();
    if (!in || llvm::isa<clang::TranslationUnitDecl>(in)) return {};
    if (const auto *function = llvm::dyn_cast<clang::FunctionDecl>(in)) return KeyOf(function) + "::";
    if (const auto *record = llvm::dyn_cast<clang::RecordDecl>(in)) return NameOf(record) + "::";
    return llvm::cast<clang::NamespaceDecl>(in)->getQualifiedNameAsString() + "::";
  }

  std::string NameOf(const clang::RecordDecl *record)
  {
    const clang::TypedefNameDecl *alias = record->getTypedefNameForAnonDecl();
    if (!record->getIdentifier() && !alias) return Scope(record) + "unnamed " + record->getKindName().str();
    if (FunctionAround(record)) return Scope(record) + (alias ? alias->getNameAsString() : record->getNameAsString());
    clang::QualType type = context.getTypeDeclType(record);
    std::string functions;
    AddFunctions(type, functions);
    return Written(type) + (functions.empty() ? "" : "\x1f" + functions);
  }

  // The functions that the types a type is made of are in. Clang leaves them out: `Box<Local>` can be
  // two types, of the `Local` of one function and that of another.
  void AddFunctions(clang::QualType type, std::string &out_text)
  {
    type = type.getCanonicalType();
    if (const auto *tag = type->getAs<clang::TagType>()) {
      const clang::TagDecl *decl = tag->getDecl();
      const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(decl);
      if (record && record->isLambda()) return; // told by its shape
      if (const clang::FunctionDecl *around = FunctionAround(decl)) { out_text += KeyOf(around) + ";"; return; }
      if (const auto *made = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(decl)) AddFunctions(made->getTemplateArgs().asArray(), out_text);
      if (const auto *in = llvm::dyn_cast<clang::RecordDecl>(decl->getDeclContext())) AddFunctions(context.getTypeDeclType(in), out_text);
    } else if (const auto *array = type->getAsArrayTypeUnsafe()) {
      AddFunctions(array->getElementType(), out_text);
    } else if (const auto *function = type->getAs<clang::FunctionProtoType>()) {
      AddFunctions(function->getReturnType(), out_text);
      for (clang::QualType parameter : function->getParamTypes()) AddFunctions(parameter, out_text);
    } else if (const auto *member = type->getAs<clang::MemberPointerType>()) {
      AddFunctions(clang::QualType(member->getClass(), 0), out_text);
      AddFunctions(member->getPointeeType(), out_text);
    } else if (clang::QualType to = type->getPointeeType(); !to.isNull()) {
      AddFunctions(to, out_text);
    }
  }
  void AddFunctions(llvm::ArrayRef<clang::TemplateArgument> arguments, std::string &out_text)
  {
    for (const clang::TemplateArgument &argument : arguments) {
      if (argument.getKind() == clang::TemplateArgument::Type) AddFunctions(argument.getAsType(), out_text);
      if (argument.getKind() == clang::TemplateArgument::Pack) AddFunctions(argument.pack_elements(), out_text);
    }
  }

  // How clang writes a type, with what a lambda captures in place of `(lambda)`: a template made
  // from one with other captures is another type, not the same with another layout.
  std::string Written(clang::QualType type)
  {
    std::string text = type.getAsString(policy);
    if (text.find("(lambda)") == std::string::npos) return text;
    clang::PrintingPolicy with_places = policy;
    with_places.AnonymousTagLocations = true;
    text = type.getAsString(with_places);
    std::string out_text;
    for (UZ at = 0;;) {
      UZ open = text.find("(lambda at ", at);
      out_text += text.substr(at, open - at);
      if (open == std::string::npos) return out_text;
      std::string shape;
      UZ end = open;
      for (UZ i = 0; i < lambdas.size(); i++) {
        clang::PresumedLoc place = sources.getPresumedLoc(lambdas[i]->getLocation());
        if (place.isInvalid()) continue;
        std::string written = "(lambda at " + std::string(place.getFilename()) + ":" + std::to_string(place.getLine()) + ":" + std::to_string(place.getColumn()) + ")";
        if (text.compare(open, written.size(), written) != 0) continue;
        shape = " " + std::to_string(out.lambdas[i].shape);
        end = open + written.size();
        break;
      }
      if (end == open) end = std::min(text.find(')', open), text.size() - 1) + 1;
      out_text += "(lambda" + shape + ")";
      at = end;
    }
  }

  std::string TypeText(clang::QualType type)
  {
    std::string text = Written(type.getCanonicalType());
    // What has no name is what it contains.
    const clang::Type *inner = type.getCanonicalType()->getBaseElementTypeUnsafe();
    const auto *record = inner->getAsRecordDecl();
    if (record && !record->getIdentifier() && record->isCompleteDefinition() && !record->isDependentType() && !record->isInvalidDecl()) {
      text += "{";
      for (const clang::FieldDecl *field : record->fields()) {
        text += TypeText(field->getType()) + " " + field->getNameAsString();
        if (field->isBitField()) text += " : " + std::to_string(field->getBitWidthValue(context));
        text += ";";
      }
      text += "}";
    }
    return text;
  }

  std::string SourceOf(clang::SourceRange range)
  {
    clang::CharSourceRange whole = clang::CharSourceRange::getTokenRange(sources.getExpansionRange(range).getAsRange());
    return clang::Lexer::getSourceText(whole, sources, context.getLangOpts()).str();
  }

  bool VisitLambdaExpr(clang::LambdaExpr *lambda)
  {
    clang::CXXRecordDecl *record = lambda->getLambdaClass();
    if (record->isDependentContext() || !seen.insert(record).second) return true;
    LambdaInfo info;
    const clang::FunctionDecl *around = FunctionAround(record);
    if (around) {
      info.context = KeyOf(around);
    } else {
      info.at_namespace_scope = true;
      const auto *named = llvm::dyn_cast_or_null<clang::NamedDecl>(record->getLambdaContextDecl());
      info.context = !named ? "at namespace scope" : "at " + (llvm::isa<clang::ParmVarDecl>(named) ? named->getQualifiedNameAsString() : Scope(named) + named->getNameAsString());
      if (const auto *made = llvm::dyn_cast_or_null<clang::VarTemplateSpecializationDecl>(named)) {
        llvm::raw_string_ostream text(info.context);
        clang::printTemplateArgumentList(text, made->getTemplateArgs().asArray(), policy);
      }
    }
    std::string shape;
    const clang::ASTRecordLayout &layout = context.getASTRecordLayout(record);
    shape += std::to_string(layout.getSize().getQuantity()) + ";";
    for (const clang::FieldDecl *field : record->fields()) shape += TypeText(field->getType()) + ";";
    for (const clang::LambdaCapture &capture : lambda->captures()) {
      shape += capture.capturesThis() ? "this" : capture.capturesVariable() ? capture.getCapturedVar()->getNameAsString() : "?";
      shape += capture.getCaptureKind() == clang::LCK_ByRef ? "&," : ",";
    }
    const clang::CXXMethodDecl *call = record->getLambdaCallOperator();
    shape += TypeText(call->getType());
    if (const clang::TemplateParameterList *parameters = lambda->getTemplateParameterList()) shape += "<" + std::to_string(parameters->size()) + ">";
    info.shape = HashText(shape, false);
    info.body = HashText(SourceOf(lambda->getSourceRange()), true);
    lambda_keys[record] = info.context + "#" + std::to_string(lambda_counts[info.context]++);
    lambdas.push_back(record);
    out.lambdas.push_back(std::move(info));
    return true;
  }

  bool VisitVarDecl(clang::VarDecl *variable)
  {
    if (!variable->hasGlobalStorage() || variable->isInvalidDecl() || variable->getDeclContext()->isDependentContext() || variable->getType()->isDependentType()) return true;
    if (variable->isTemplated() || !seen.insert(variable).second) return true;
    if (!variable->isStaticLocal()) {
      if (variable->isThisDeclarationADefinition()) globals.push_back(variable);
      return true;
    }
    const clang::FunctionDecl *around = FunctionAround(variable);
    VariableInfo info;
    info.spelled = variable->getNameAsString();
    info.name = (around ? KeyOf(around) : "") + "::" + info.spelled;
    info.in_function = true;
    info.type = Mix(HashText(TypeText(variable->getType()), false), (U64)context.getTypeSizeInChars(variable->getType()).getQuantity() * 2 + (variable->getTLSKind() != clang::VarDecl::TLS_None));
    // When only the wanted functions are compiled there's no code to compare for the rest.
    if (variable->hasInit() && (!state.request.whole || !variable->hasConstantInitialization())) {
      clang::ODRHash hash;
      hash.AddStmt(variable->getInit());
      info.dynamic_init = Mix(hash.CalculateHash(), HashText(SourceOf(variable->getInit()->getSourceRange()), true)) | 1;
    }
    out.statics.push_back(std::move(info));
    return true;
  }

  bool VisitRecordDecl(clang::RecordDecl *record)
  {
    if (!state.request.whole && record->isThisDeclarationADefinition() && FunctionAround(record)) local_records.push_back(record);
    return true;
  }

  void AddRecord(const clang::RecordDecl *record)
  {
    record = record->getDefinition();
    if (!record || record->isDependentType() || record->isInvalidDecl() || !record->isCompleteDefinition() || !seen.insert(record).second) return;
    const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record);
    if (cxx && (cxx->isLambda() || cxx->isDependentContext())) return;
    bool of_a_library = sources.isInSystemHeader(sources.getExpansionLoc(record->getLocation()));
    // An unnamed one in a function is part of the variable it's for.
    if (!record->getIdentifier() && !record->getTypedefNameForAnonDecl() && (of_a_library || FunctionAround(record))) return;
    RecordInfo info;
    info.name = NameOf(record);
    const clang::ASTRecordLayout &layout = context.getASTRecordLayout(record);
    U64 hash = Mix((U64)layout.getSize().getQuantity(), (U64)layout.getAlignment().getQuantity());
    hash = Mix(hash, (U64)record->getTagKind() == (U64)clang::TagTypeKind::Union);
    if (cxx) {
      info.is_dynamic = cxx->isDynamicClass();
      hash = Mix(hash, info.is_dynamic * 2u + layout.hasOwnVFPtr());
      for (const clang::CXXBaseSpecifier &base : cxx->bases()) {
        const clang::CXXRecordDecl *type = base.getType()->getAsCXXRecordDecl();
        if (!type) continue;
        hash = Mix(hash, HashText(TypeText(base.getType()), false));
        hash = Mix(hash, base.isVirtual() ? ~0ull : (U64)layout.getBaseClassOffset(type).getQuantity());
      }
    }
    if (cxx && info.is_dynamic && !of_a_library) {
      for (const clang::CXXMethodDecl *method : cxx->methods()) {
        if (method->isVirtual()) hash = Mix(hash, HashText(method->getNameAsString() + TypeText(method->getType()), false));
      }
    }
    unsigned index = 0;
    for (const clang::FieldDecl *field : record->fields()) {
      U64 offset = layout.getFieldOffset(index++);
      hash = Mix(hash, offset);
      if (of_a_library) continue;
      std::string type = TypeText(field->getType());
      if (field->isBitField()) type += " : " + std::to_string(field->getBitWidthValue(context));
      info.fields.push_back({field->getNameAsString(), std::move(type), offset});
    }
    info.layout = hash;
    out.records.push_back(std::move(info));
  }

  void AddEnum(const clang::EnumDecl *e)
  {
    e = e->getDefinition();
    if (!e || e->isDependentType() || !e->isComplete() || !seen.insert(e).second || sources.isInSystemHeader(sources.getExpansionLoc(e->getLocation()))) return;
    EnumInfo info;
    for (const clang::EnumConstantDecl *value : e->enumerators()) info.values.push_back({value->getNameAsString(), value->getInitVal().getExtValue()});
    if (info.values.empty()) return;
    const clang::TypedefNameDecl *alias = e->getTypedefNameForAnonDecl();
    info.name = Scope(e) + (e->getIdentifier() ? e->getNameAsString() : alias ? alias->getNameAsString() : "unnamed enum");
    out.enums.push_back(std::move(info));
  }

  void AddTypes()
  {
    if (!state.request.whole) {
      for (const clang::RecordDecl *record : local_records) AddRecord(record);
      return;
    }
    // By index: laying one out can make types.
    for (UZ i = 0; i < context.getTypes().size(); i++) {
      const clang::Type *type = context.getTypes()[(unsigned)i];
      if (const auto *record = llvm::dyn_cast<clang::RecordType>(type)) AddRecord(record->getDecl());
      else if (const auto *e = llvm::dyn_cast<clang::EnumType>(type)) AddEnum(e->getDecl());
    }
  }
};

// ---- From the parser to the code generator ------------------------------------

// Decides what gets parsed in full and what reaches the code generator, and talks to the engine.
struct PatchConsumer : clang::ASTConsumer
{
  UnitState &state;
  clang::CompilerInstance &compiler;
  llvm::LLVMContext &llvm_context;
  clang::CodeGenerator *gen = nullptr; // never freed: the process ends first

  // What the parser said, to say it again to another generator. A `whole` compilation needs
  // one that hasn't seen anything: what it numbers first gets the first number, as in the program.
  enum class Said : U8 { TOP_LEVEL, INLINE, TAG, TAG_REQUIRED, STATIC_MEMBER, VTABLE, TENTATIVE };
  std::vector<std::pair<Said, void *>> said;
  std::vector<std::pair<Said, void *>> late; // what the generator has yet to be told
  std::vector<clang::Decl *> held; // wanted functions, until it's known how their lambdas are numbered

  PatchConsumer(UnitState &unit, clang::CompilerInstance &ci, llvm::LLVMContext &llvm) : state(unit), compiler(ci), llvm_context(llvm) { NewGenerator(); }

  void NewGenerator()
  {
    gen = clang::CreateLLVMCodeGen(compiler.getDiagnostics(), "live", &compiler.getVirtualFileSystem(), compiler.getHeaderSearchOpts(),
                                   compiler.getPreprocessorOpts(), compiler.getCodeGenOpts(), llvm_context);
  }

  bool Whole() const { return state.comparing || (state.patching && state.request.whole); }

  // Which of the wanted functions this is; -1 for none.
  int IsWantedIndex(const clang::Decl *decl) const
  {
    if (!state.patching || state.request.whole) return -1;
    const clang::SourceManager &sources = compiler.getSourceManager();
    auto [file, offset] = sources.getDecomposedExpansionLoc(decl->getLocation());
    if (file != state.rest_id) return -1;
    UZ skip = state.request.rest_line.size();
    for (UZ i = 0; i < state.request.functions.size(); i++) {
      const WantedFunction &wanted = state.request.functions[i];
      if (offset >= wanted.begin + skip && offset < wanted.end + skip) return (int)i;
    }
    return -1;
  }
  bool IsWanted(const clang::Decl *decl) const { return IsWantedIndex(decl) >= 0; }

  void Initialize(clang::ASTContext &context) override
  {
    state.symbols = new ProgramSymbols(state, context); // PatchAction gives it to the context
    gen->Initialize(context);
  }

  // Inline, constexpr and template functions are parsed in full: others may need
  // their bodies. So are all those in headers, to have all of the unit but its source files' functions.
  bool shouldSkipFunctionBody(clang::Decl *decl) override
  {
    if (Whole()) return false;
    const clang::FunctionDecl *function = decl->getAsFunction();
    if (!function || function->isInlined() || function->isTemplated() || function->isConstexpr()) return false;
    if (state.patching) return !IsWanted(decl);
    const clang::SourceManager &sources = compiler.getSourceManager();
    clang::FileID file = sources.getFileID(sources.getExpansionLoc(decl->getLocation()));
    clang::OptionalFileEntryRef entry = sources.getFileEntryRefForID(file);
    return file == sources.getMainFileID() || !entry || entry->getName().ends_with(REST_SUFFIX) ||
           std::any_of(state.files.begin(), state.files.end(), [&](const LiveFile &source) { return entry->getName() == source.path; });
  }

  bool HandleTopLevelDecl(clang::DeclGroupRef group) override
  {
    for (clang::Decl *decl : group) {
      said.push_back({Said::TOP_LEVEL, decl});
      if (!Whole()) Give(decl);
    }
    return true;
  }

  void Give(clang::Decl *decl)
  {
    // A namespace comes as one declaration once it's closed.
    if (llvm::isa<clang::NamespaceDecl>(decl) || llvm::isa<clang::LinkageSpecDecl>(decl)) {
      for (clang::Decl *inner : llvm::cast<clang::DeclContext>(decl)->decls()) Give(inner);
      return;
    }
    auto *function = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (function && function->hasSkippedBody()) return;
    // What must be in the object whatever uses it is in the program already. The
    // rest the generator keeps, and emits only if a wanted function uses it.
    int wanted = IsWantedIndex(decl);
    auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
    bool is_new = wanted >= 0 && state.request.functions[(UZ)wanted].is_added;
    // (An edited TEST(A, b) has a variable too, which registered it when the program started.)
    if ((function ? wanted < 0 : variable && !is_new) && compiler.getASTContext().DeclMustBeEmitted(decl)) return;
    if (variable && is_new && variable->isThisDeclarationADefinition()) state.added_variables.push_back(variable);
    if (function && wanted >= 0 && function->doesThisDeclarationHaveABody()) {
      if (state.request.functions[(UZ)wanted].only_if_placed) {
        PlaceFinder places;
        places.TraverseDecl(function);
        if (!places.found) { state.skipped.push_back(std::to_string(wanted)); return; } // the program's will do
      }
      // A static function would only be emitted if this object used it.
      if (!function->hasAttr<clang::UsedAttr>()) function->addAttr(clang::UsedAttr::CreateImplicit(compiler.getASTContext()));
      state.symbols->known[function->getCanonicalDecl()] = false; // the program's is the old one
      state.found.push_back({(UZ)wanted, function});
      held.push_back(function);
      return;
    }
    Tell(Said::TOP_LEVEL, decl);
  }

  void HandleInlineFunctionDefinition(clang::FunctionDecl *decl) override
  {
    said.push_back({Said::INLINE, decl});
    if (!Whole()) Tell(Said::INLINE, decl);
  }
  void HandleTagDeclDefinition(clang::TagDecl *decl) override
  {
    said.push_back({Said::TAG, decl});
    if (!Whole()) Tell(Said::TAG, decl);
  }
  void HandleTagDeclRequiredDefinition(const clang::TagDecl *decl) override
  {
    said.push_back({Said::TAG_REQUIRED, const_cast<clang::TagDecl *>(decl)});
    if (!Whole()) Tell(Said::TAG_REQUIRED, const_cast<clang::TagDecl *>(decl));
  }
  void HandleCXXStaticMemberVarInstantiation(clang::VarDecl *decl) override
  {
    said.push_back({Said::STATIC_MEMBER, decl});
    // `static inline` members come this way, used or not. Those too are in the program.
    if (!Whole() && !compiler.getASTContext().DeclMustBeEmitted(decl)) Tell(Said::STATIC_MEMBER, decl);
  }
  void HandleVTable(clang::CXXRecordDecl *record) override
  {
    said.push_back({Said::VTABLE, record});
    if (!Whole() && !state.symbols->HasVTable(record)) Tell(Said::VTABLE, record);
  }
  void CompleteTentativeDefinition(clang::VarDecl *decl) override { said.push_back({Said::TENTATIVE, decl}); }

  // Tells the generator, which gives things their names when it's told of them. In a patch that has to
  // wait until lambdas have theirs: whatever is made from one is named after it.
  void Tell(Said what, void *decl)
  {
    if (state.patching) late.push_back({what, decl});
    else SayAgain({{what, decl}});
  }

  void SayAgain(const std::vector<std::pair<Said, void *>> &list)
  {
    for (auto [what, decl] : list) {
      switch (what) {
      case Said::TOP_LEVEL: gen->HandleTopLevelDecl(clang::DeclGroupRef((clang::Decl *)decl)); break;
      case Said::INLINE: gen->HandleInlineFunctionDefinition((clang::FunctionDecl *)decl); break;
      case Said::TAG: gen->HandleTagDeclDefinition((clang::TagDecl *)decl); break;
      case Said::TAG_REQUIRED: gen->HandleTagDeclRequiredDefinition((clang::TagDecl *)decl); break;
      case Said::STATIC_MEMBER: gen->HandleCXXStaticMemberVarInstantiation((clang::VarDecl *)decl); break;
      case Said::VTABLE: gen->HandleVTable((clang::CXXRecordDecl *)decl); break;
      case Said::TENTATIVE: gen->CompleteTentativeDefinition((clang::VarDecl *)decl); break;
      }
    }
  }

  // ---- How lambdas are named
  //
  // Clang numbers the lambdas of a function as it comes to them, so adding one renames those after
  // it, and code of one could replace another's. The engine knows which is which and says what number
  // each has in the program: "$3", a unit-local count, or "U2", the ABI's number, which the parser gives and which can
  // be set. "$" ones can only be made to happen: by naming them in order, with made-up ones for the gaps.

  llvm::StringRef CallName(clang::CXXRecordDecl *lambda) { return gen->GetMangledName(clang::GlobalDecl(lambda->getLambdaCallOperator())); }

  std::string IdOf(clang::CXXRecordDecl *lambda)
  {
    if (lambda->getLambdaManglingNumber()) return "U" + std::to_string(lambda->getLambdaManglingNumber());
    llvm::StringRef name = CallName(lambda);
    // The last one: those before are what it's in.
    UZ at = name.rfind("$_");
    if (at == llvm::StringRef::npos) return {};
    return "$" + name.substr(at + 2).take_while([](char c) { return c >= '0' && c <= '9'; }).str();
  }

  // Its call operator: clang finds one by looking it up, and doesn't find this one.
  clang::CXXMethodDecl *MakeLambda(clang::DeclContext *in)
  {
    clang::ASTContext &context = compiler.getASTContext();
    clang::TypeSourceInfo *type = context.getTrivialTypeSourceInfo(context.getFunctionType(context.VoidTy, {}, {}));
    auto *record = clang::CXXRecordDecl::CreateLambda(context, in, type, {}, 0, false, clang::LCD_None);
    record->startDefinition();
    clang::DeclarationName name = context.DeclarationNames.getCXXOperatorName(clang::OO_Call);
    auto *call = clang::CXXMethodDecl::Create(context, record, {}, {name, {}}, type->getType(), type, clang::SC_None, false, true,
                                              clang::ConstexprSpecKind::Unspecified, {});
    call->setAccess(clang::AS_public);
    record->addDecl(call);
    record->completeDefinition();
    return call;
  }

  bool ForceIds(const std::vector<clang::CXXRecordDecl *> &lambdas, const std::vector<std::string> &ids)
  {
    std::map<U64, clang::CXXRecordDecl *> at_namespace_scope;
    std::map<const clang::DeclContext *, std::map<U64, clang::CXXRecordDecl *>> in_functions;
    for (UZ i = 0; i < lambdas.size() && i < ids.size(); i++) {
      if (ids[i].empty()) continue;
      U64 number = strtoull(ids[i].c_str() + 1, nullptr, 10);
      if (ids[i][0] == '$') {
        const clang::DeclContext *function = lambdas[i]->getParentFunctionOrMethod();
        if (lambdas[i]->getLambdaManglingNumber()) return false;
        (function ? in_functions[function] : at_namespace_scope)[number] = lambdas[i];
        continue;
      }
      clang::CXXRecordDecl::LambdaNumbering numbering = lambdas[i]->getLambdaNumbering();
      numbering.HasKnownInternalLinkage |= numbering.ManglingNumber == 0;
      numbering.ManglingNumber = (unsigned)number;
      lambdas[i]->setLambdaNumbering(numbering);
    }
    // Namespace scope first: its count goes up with every one made anywhere.
    auto name_in_order = [&](const std::map<U64, clang::CXXRecordDecl *> &wanted) {
      U64 next = 0;
      for (auto [number, lambda] : wanted) {
        if (number > 100000) return false;
        for (; next < number; next++) gen->GetMangledName(clang::GlobalDecl(MakeLambda(lambda->getDeclContext())));
        if (IdOf(lambda) != "$" + std::to_string(number)) return false;
        next++;
      }
      return true;
    };
    if (!name_in_order(at_namespace_scope)) return false;
    for (const auto &[function, wanted] : in_functions) {
      if (!name_in_order(wanted)) return false;
    }
    return true;
  }

  // Lines moved: is there anything but the wanted functions that's told on which it is?
  void CheckPlaces()
  {
    if (state.request.places_from == ~(UZ)0) return;
    const clang::SourceManager &sources = compiler.getSourceManager();
    auto check = [&](auto &again, clang::Decl *decl) -> void {
      if (llvm::isa<clang::NamespaceDecl, clang::LinkageSpecDecl>(decl)) {
        for (clang::Decl *inner : llvm::cast<clang::DeclContext>(decl)->decls()) again(again, inner);
        return;
      }
      auto [file, offset] = sources.getDecomposedExpansionLoc(decl->getEndLoc());
      if (file != state.rest_id || offset < state.request.places_from + state.request.rest_line.size() || IsWantedIndex(decl) >= 0) return;
      PlaceFinder places;
      places.TraverseDecl(decl);
      if (places.found) FailPatch(state, "\x01lines moved, and something outside plain functions may be told which one it's on");
    };
    for (auto [what, decl] : said) {
      if (what == Said::TOP_LEVEL) check(check, (clang::Decl *)decl);
    }
  }

  // ---- What a macro adds
  //
  // `TEST(A, b) { }` can make a class, a variable that registers it and a function. They can be added to
  // the program like a function if nothing that was there means something else now. Returns what's in the way.

  std::string CheckAdded(clang::Decl *decl, int wanted)
  {
    if (llvm::isa<clang::EmptyDecl, clang::StaticAssertDecl>(decl)) return {};
    auto *named = llvm::dyn_cast<clang::NamedDecl>(decl);
    auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(decl);
    auto *function = llvm::dyn_cast<clang::FunctionDecl>(decl);
    auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
    if (!named || !(record || function || variable || llvm::isa<clang::TypedefNameDecl>(decl)) || (!named->getIdentifier() && !llvm::isa<clang::CXXMethodDecl>(decl))) {
      return "a macro adds more than classes, functions and variables";
    }
    if (named->isTemplated() || llvm::isa<clang::ClassTemplateSpecializationDecl, clang::VarTemplateSpecializationDecl>(decl) ||
        (function && function->getTemplateSpecializationKind() != clang::TSK_Undeclared)) return "a macro adds a template, or a case of one";
    if (variable && variable->getTLSKind() != clang::VarDecl::TLS_None) return "a macro adds a thread_local variable";
    if (record && record->isThisDeclarationADefinition()) {
      for (const clang::FriendDecl *with : record->friends()) {
        if (with->getFriendDecl()) return "a macro adds a class with a friend"; // which others can find
      }
    }
    std::string name = named->getNameAsString();
    if (IsWantedIndex(named->getCanonicalDecl()) != wanted) return "`" + name + "` was declared already";
    // A member of what it adds: found only through that.
    if (const auto *in = llvm::dyn_cast<clang::CXXRecordDecl>(named->getDeclContext())) {
      return IsWantedIndex(in) == wanted ? std::string() : "a macro adds to `" + in->getNameAsString() + "`";
    }
    if (state.names_before.contains(name)) return "`" + name + "` is a name headers use too";
    if (MentionsAny(state.request.old_text, {name})) return "the file already mentioned `" + name + "`";
    for (const clang::DeclContext *in = named->getDeclContext(); in; in = in->getParent()) {
      if (in->isTransparentContext()) continue;
      for (const clang::NamedDecl *other : in->lookup(named->getDeclName())) {
        if (IsWantedIndex(other) != wanted) return "`" + name + "` already means something";
      }
    }
    return {};
  }

  void CheckMacros()
  {
    if (std::none_of(state.request.functions.begin(), state.request.functions.end(), [](const WantedFunction &f) { return f.is_added && f.is_macro; })) return;
    UnitSummary ignored;
    NameCollector inside(state, compiler.getASTContext(), ignored);
    auto check = [&](auto &again, clang::Decl *decl) -> void {
      if (llvm::isa<clang::NamespaceDecl, clang::LinkageSpecDecl>(decl)) { // one it's in, or its own
        for (clang::Decl *inner : llvm::cast<clang::DeclContext>(decl)->decls()) again(again, inner);
        return;
      }
      int wanted = IsWantedIndex(decl);
      if (wanted < 0 || !state.request.functions[(UZ)wanted].is_added || !state.request.functions[(UZ)wanted].is_macro) return;
      if (std::string why = CheckAdded(decl, wanted); !why.empty()) FailPatch(state, "\x01" + why);
      // The function's lambdas get their numbers from the engine; these wouldn't.
      if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(decl); !function || !function->doesThisDeclarationHaveABody()) inside.TraverseDecl(decl);
    };
    for (auto [what, decl] : said) {
      if (what == Said::TOP_LEVEL) check(check, (clang::Decl *)decl);
    }
    if (!ignored.lambdas.empty()) FailPatch(state, "\x01a macro adds a lambda outside its function");
  }

  static std::vector<const llvm::GlobalVariable *> VariablesIn(const llvm::Function &function)
  {
    std::vector<const llvm::GlobalVariable *> variables;
    llvm::SmallVector<const llvm::User *, 16> look;
    for (const llvm::BasicBlock &block : function) {
      for (const llvm::Instruction &instruction : block) look.push_back(&instruction);
    }
    while (!look.empty()) {
      const llvm::User *user = look.pop_back_val();
      for (const llvm::Use &use : user->operands()) {
        if (const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(use.get())) variables.push_back(global);
        else if (llvm::isa<llvm::ConstantExpr>(use.get())) look.push_back(llvm::cast<llvm::User>(use.get()));
      }
    }
    return variables;
  }

  // The initializers of the variables a macro added, which are to run. The unit's other ones ran when the program started.
  std::vector<std::string> AddedConstructors(llvm::Module &module)
  {
    std::vector<std::string> constructors;
    if (state.added_variables.empty()) return constructors;
    std::unordered_set<std::string> added;
    for (const clang::VarDecl *variable : state.added_variables) {
      std::string name = gen->GetMangledName(clang::GlobalDecl(variable)).str();
      const llvm::GlobalVariable *global = module.getGlobalVariable(name, true);
      if (state.HasSymbol(name, variable->isExternallyVisible())) FailPatch(state, "\x01`" + Demangle(name) + "` is already defined");
      if (global && !global->isDeclaration()) added.insert(name);
      else if (compiler.getASTContext().DeclMustBeEmitted(variable)) FailPatch(state, NOT_EMITTED);
    }
    for (llvm::Function &function : module) {
      if (function.isDeclaration() || !function.getName().starts_with("__cxx_global_var_init")) continue;
      bool is_added = false;
      std::string unknown;
      for (const llvm::GlobalVariable *variable : VariablesIn(function)) {
        if (added.contains(variable->getName().str())) is_added = true;
        else if (!variable->isDeclaration() && !variable->isConstant() && !variable->hasPrivateLinkage()) unknown = variable->getName().str();
      }
      if (is_added) {
        function.setLinkage(llvm::GlobalValue::ExternalLinkage); // nothing refers to it, so it would be dropped
        function.setComdat(nullptr);
        constructors.push_back(function.getName().str());
      } else if (!unknown.empty()) {
        FailPatch(state, "\x01`" + Demangle(unknown) + "` was added, and may need its constructor run");
      }
    }
    if (llvm::GlobalVariable *list = module.getGlobalVariable("llvm.global_ctors")) list->eraseFromParent();
    for (const char *kind : {"_GLOBAL__", "__cxx_global_var_init"}) { // the first call the others
      for (llvm::Function &function : llvm::make_early_inc_range(module)) {
        if (!function.hasLocalLinkage() || !function.getName().starts_with(kind)) continue;
        function.removeDeadConstantUsers();
        if (function.use_empty()) function.eraseFromParent();
      }
    }
    return constructors;
  }

  // Whether it's the function whose body is written there: a macro can make others besides, and can put the body in a lambda.
  bool HasTheBody(const clang::FunctionDecl *function, const WantedFunction &wanted) const
  {
    auto [file, offset] = compiler.getSourceManager().getDecomposedExpansionLoc(function->getEndLoc());
    return file == state.rest_id && offset + 1 == wanted.end + state.request.rest_line.size();
  }

  // ---- The end of the unit, and all of the conversation

  void HandleTranslationUnit(clang::ASTContext &context) override
  {
    if (!state.patching) {
      if (!Whole()) gen->HandleTranslationUnit(context);
      return;
    }
    clang::DiagnosticsEngine &diags = compiler.getDiagnostics();
    if (diags.hasErrorOccurred()) FailPatch(state, state.errors.empty() ? "it doesn't compile" : state.errors);
    if (state.comparing && !state.split) { // none of the changed files is in it
      Pack reply;
      reply.Number(0);
      reply.Text("\x02");
      reply.Send(state.after_socket);
      if (state.reply >= 0) reply.Send(state.reply);
      _exit(0);
    }

    UnitSummary summary;
    NameCollector names(state, context, summary);
    if (state.request.whole) {
      const clang::SourceManager &sources = compiler.getSourceManager();
      for (auto [what, decl] : said) {
        if (what != Said::TOP_LEVEL) continue;
        auto *top = (clang::Decl *)decl;
        if (!sources.isInSystemHeader(sources.getExpansionLoc(top->getLocation()))) names.TraverseDecl(top);
      }
      for (auto it = sources.fileinfo_begin(); it != sources.fileinfo_end(); ++it) {
        std::string path = it->first.getFileEntry().tryGetRealPathName().str();
        if (path.empty()) path = it->first.getName().str();
        if (path.ends_with(REST_SUFFIX)) path.resize(path.size() - strlen(REST_SUFFIX));
        summary.files.push_back(std::move(path));
      }
    } else {
      CheckMacros();
      CheckPlaces();
      CallInliner inliner{compiler.getSourceManager()}; // what's read after the checkpoint
      for (auto [what, decl] : said) {
        if (what == Said::TOP_LEVEL) inliner.TraverseDecl((clang::Decl *)decl);
      }
      if (inliner.found) FailPatch(state, "\x01a function may have copies of others in it");
      if (held.empty() && state.skipped.size() == state.request.functions.size()) FailPatch(state, "\x02"); // nothing to change
      for (clang::Decl *decl : held) names.TraverseDecl(decl);
    }
    names.AddTypes();
    for (UZ i = 0; i < names.lambdas.size(); i++) {
      if (unsigned number = names.lambdas[i]->getLambdaManglingNumber()) summary.lambdas[i].id = "U" + std::to_string(number);
    }
    state.times.front_ms = NowMs() - state.started - state.times.fork_ms;
    Pack said_names;
    said_names.Number(1);
    PackNames(said_names, summary);
    said_names.Real(state.times.front_ms);
    said_names.Real(state.times.common_ms);
    Unpack answer;
    if (!said_names.Send(state.reply) || !answer.Receive(state.reply)) _exit(0);
    std::vector<std::string> ids = UnpackList(answer);

    double code_start = NowMs();
    if (state.request.whole) {
      NewGenerator();
      gen->Initialize(context);
    }
    if (!ForceIds(names.lambdas, ids)) FailPatch(state, "\x01the live compiler can't name a lambda as the program does");
    SayAgain(state.request.whole ? said : late);
    for (clang::Decl *decl : held) gen->HandleTopLevelDecl(clang::DeclGroupRef(decl));
    gen->HandleTranslationUnit(context);
    if (diags.hasErrorOccurred() || !gen->GetModule()) FailPatch(state, state.errors.empty() ? "it doesn't compile" : state.errors);
    llvm::Module &module = *gen->GetModule();
    for (UZ i = 0; i < names.lambdas.size(); i++) {
      summary.lambdas[i].id = IdOf(names.lambdas[i]);
      if (i < ids.size() && !ids[i].empty() && ids[i] != summary.lambdas[i].id) FailPatch(state, "\x01the live compiler can't name a lambda as the program does");
    }

    state.times.code_ms = NowMs() - code_start;
    if (state.request.names_only) {
      Pack reply;
      reply.Number(1);
      PackNames(reply, summary);
      reply.Real(state.times.code_ms);
      reply.Real(0);
      reply.Send(state.reply);
      _exit(0);
    }
    if (state.request.whole) FinishWhole(module, names, summary);
    FinishPart(module);
  }

  void FinishPart(llvm::Module &module)
  {
    // A patch without one of its functions would look applied and change nothing.
    std::vector<std::string> wanted;
    for (UZ i = 0; i < state.request.functions.size(); i++) {
      if (std::find(state.skipped.begin(), state.skipped.end(), std::to_string(i)) != state.skipped.end()) continue;
      bool emitted = false;
      for (auto [index, function] : state.found) {
        if (index != i) continue;
        clang::GlobalDecl global = llvm::isa<clang::CXXConstructorDecl>(function)  ? clang::GlobalDecl(llvm::cast<clang::CXXConstructorDecl>(function), clang::Ctor_Base)
                                   : llvm::isa<clang::CXXDestructorDecl>(function) ? clang::GlobalDecl(llvm::cast<clang::CXXDestructorDecl>(function), clang::Dtor_Base)
                                                                                   : clang::GlobalDecl(function);
        std::string name = gen->GetMangledName(global).str();
        const llvm::Function *code = module.getFunction(name);
        if (!code || code->isDeclaration()) continue;
        // One the program has is another file's, or a macro made a name that was taken.
        if (state.request.functions[i].is_added && state.HasSymbol(name, !code->hasLocalLinkage())) FailPatch(state, "\x01`" + Demangle(name) + "` is already defined");
        // A name made of its line, for one: the program would go on calling what it has under the old one.
        if (!state.request.functions[i].is_added && !state.HasSymbol(name, !code->hasLocalLinkage())) FailPatch(state, "\x01the program has no `" + Demangle(name) + "`");
        // Its callers have copies of it.
        if (!state.request.functions[i].is_added && code->hasFnAttribute(llvm::Attribute::AlwaysInline)) FailPatch(state, "\x01`" + Demangle(name) + "` is always inlined");
        emitted |= HasTheBody(function, state.request.functions[i]);
        wanted.push_back(name);
      }
      if (!emitted) FailPatch(state, NOT_EMITTED);
    }
    std::vector<std::string> emitted;
    DropKnown(module, state, emitted);
    std::vector<std::string> constructors = AddedConstructors(module);
    // What gets at a thread_local variable for the first time also has to initialize it, which isn't in here.
    for (const llvm::Function &function : module) {
      llvm::StringRef name = function.getName();
      if (name.starts_with("_ZTW") && !state.HasSymbol({name.data(), name.size()}, !function.hasLocalLinkage())) FailPatch(state, "\x01a thread_local variable is used for the first time");
    }
    // A static function keeps its local linkage, so it's told by where it comes from:
    // anything local and mangled that isn't inside another function (a lambda) is a wanted one.
    for (llvm::Function &function : module) {
      if (!function.isDeclaration() && function.hasLocalLinkage()) emitted.push_back(function.getName().str());
    }
    Emit(module, emitted, {}, constructors);
  }

  void FinishWhole(llvm::Module &module, const NameCollector &names, UnitSummary &summary)
  {
    double summary_start = NowMs();
    std::vector<InitFunction> init_functions;
    SummarizeModule(module, summary, init_functions);

    // What the source adds about variables.
    const clang::SourceManager &sources = compiler.getSourceManager();
    std::unordered_map<std::string_view, UZ> index;
    for (UZ i = 0; i < summary.variables.size(); i++) index.emplace(summary.variables[i].name, i);
    struct Declared { std::string file; U64 from, to; UZ variable; };
    std::vector<Declared> declared; // in order
    NameCollector &collector = const_cast<NameCollector &>(names);
    for (clang::VarDecl *variable : names.globals) {
      auto found = index.find({gen->GetMangledName(clang::GlobalDecl(variable)).data(), gen->GetMangledName(clang::GlobalDecl(variable)).size()});
      if (found == index.end()) continue;
      VariableInfo &info = summary.variables[found->second];
      info.spelled = variable->getQualifiedNameAsString();
      info.type = Mix(info.type, HashText(collector.TypeText(variable->getType()), false));
      clang::PresumedLoc at = sources.getPresumedLoc(variable->getLocation());
      clang::PresumedLoc from = sources.getPresumedLoc(variable->getBeginLoc()), to = sources.getPresumedLoc(variable->getEndLoc());
      if (at.isValid() && from.isValid() && to.isValid()) {
        declared.push_back({std::filesystem::path(at.getFilename()).filename().string(), std::min(from.getLine(), at.getLine()), std::max(to.getLine(), at.getLine()), found->second});
      }
    }
    // Which variable each init function is for: one it refers to, declared where it says.
    std::unordered_set<UZ> taken;
    for (const InitFunction &init : init_functions) {
      std::vector<std::string> refers;
      for (const llvm::GlobalVariable *variable : VariablesIn(*module.getFunction(init.name))) refers.push_back(variable->getName().str());
      auto refers_to = [&](UZ i) { return std::find(refers.begin(), refers.end(), summary.variables[i].name) != refers.end(); };
      std::string file = std::filesystem::path(init.file).filename().string();
      UZ target = summary.variables.size();
      for (const Declared &at : declared) {
        if (init.line >= at.from && init.line <= at.to && at.file == file && !taken.contains(at.variable) && refers_to(at.variable)) { target = at.variable; break; }
      }
      if (target == summary.variables.size()) { // a library's: those weren't looked at
        std::unordered_set<UZ> candidates;
        for (UZ i = 0; i < summary.variables.size(); i++) {
          if (summary.variables[i].spelled.empty() && !taken.contains(i) && refers_to(i)) candidates.insert(i);
        }
        if (candidates.size() == 1) target = *candidates.begin();
      }
      if (target == summary.variables.size()) {
        summary.startup = Mix(summary.startup, init.hash);
        continue;
      }
      taken.insert(target);
      summary.variables[target].init_function = init.name;
      summary.variables[target].dynamic_init = init.hash;
    }
    Pack reply;
    reply.Number(1);
    PackNames(reply, summary);
    reply.Real(state.times.code_ms);
    reply.Real(NowMs() - summary_start);
    PackCode(reply, summary);
    Unpack decision;
    if (!reply.Send(state.reply) || !decision.Receive(state.reply)) _exit(0);

    ModuleCut cut;
    for (std::string &name : UnpackList(decision)) cut.keep.insert(std::move(name));
    cut.constructors = UnpackList(decision);
    std::vector<std::string> locals;
    std::string missing;
    if (!CutModule(module, cut, locals, missing)) FailPatch(state, "\x01the live compiler lost `" + missing + "`");
    Emit(module, {}, locals);
  }

  [[noreturn]] void Emit(llvm::Module &module, const std::vector<std::string> &functions, const std::vector<std::string> &locals,
                         const std::vector<std::string> &constructors = {})
  {
    double back_start = NowMs();
    clang::DiagnosticsEngine &diags = compiler.getDiagnostics();
    llvm::SmallVector<char, 0> object;
    clang::EmitBackendOutput(diags, compiler.getHeaderSearchOpts(), compiler.getCodeGenOpts(), compiler.getTargetOpts(), compiler.getLangOpts(),
                             compiler.getTarget().getDataLayoutString(), &module, clang::Backend_EmitObj, &compiler.getVirtualFileSystem(),
                             std::make_unique<llvm::raw_svector_ostream>(object));
    state.times.back_ms = NowMs() - back_start;
    if (diags.hasErrorOccurred()) FailPatch(state, state.errors);
    Pack reply;
    reply.Number(1);
    reply.Text({object.data(), object.size()});
    PackList(reply, functions);
    PackList(reply, locals);
    PackList(reply, constructors);
    PackList(reply, state.skipped);
    reply.Real(state.times.fork_ms);
    reply.Real(state.times.front_ms);
    reply.Real(state.times.back_ms);
    reply.Send(state.reply);
    if (const char *trace = getenv("REDACTOR_LIVE_TRACE")) {
      if (llvm::Error error = llvm::timeTraceProfilerWrite(std::string(trace) + "." + std::to_string(getpid()) + ".json", "")) llvm::consumeError(std::move(error));
    }
    _exit(0); // skips freeing the AST
  }
};

// ---- Checkpoints ----------------------------------------------------------------

std::string PathOf(clang::FileEntryRef file)
{
  llvm::StringRef real = file.getFileEntry().tryGetRealPathName();
  return real.empty() ? RealPath(file.getName().str()) : real.str();
}

// Clang may say ./x for x.
bool SamePath(const std::string &a, const std::string &b)
{
  return a == b || std::filesystem::path(a).lexically_normal() == std::filesystem::path(b).lexically_normal();
}

// At each `#include "x.live-rest"`: leaves a checkpoint, or, in a patch, gives
// the compiler the new text. At other files: gives it the text the program was built from.
struct CheckpointHook : clang::PPCallbacks
{
  UnitState &state;
  clang::CompilerInstance &compiler;
  std::unordered_set<std::string> replaced;

  CheckpointHook(UnitState &unit, clang::CompilerInstance &ci) : state(unit), compiler(ci) {}

  void Replace(clang::OptionalFileEntryRef file, std::string text)
  {
    compiler.getSourceManager().overrideFileContents(*file, llvm::MemoryBuffer::getMemBufferCopy(text, file->getName()));
  }

  // The names of macros whose expansion can contain `word`.
  // The words, and the macros that expand to one of them one way or another.
  std::vector<std::string> MacrosWith(const std::vector<std::string> &words)
  {
    clang::Preprocessor &pp = compiler.getPreprocessor();
    llvm::DenseSet<const clang::IdentifierInfo *> with;
    std::vector<std::string> names = words;
    for (const std::string &word : words) {
      auto known = pp.getIdentifierTable().find(word);
      if (known != pp.getIdentifierTable().end()) with.insert(known->second);
    }
    for (bool again = true; again;) {
      again = false;
      for (const auto &[name, macro_state] : pp.macros()) {
        if (with.contains(name)) continue;
        const clang::MacroInfo *macro = pp.getMacroInfo(name);
        if (!macro) continue;
        for (const clang::Token &token : macro->tokens()) {
          if (!token.getIdentifierInfo() || !with.contains(token.getIdentifierInfo())) continue;
          with.insert(name);
          names.push_back(name->getName().str());
          again = true;
          break;
        }
      }
    }
    return names;
  }

  void InclusionDirective(clang::SourceLocation, const clang::Token &, llvm::StringRef name, bool, clang::CharSourceRange,
                          clang::OptionalFileEntryRef file, llvm::StringRef, llvm::StringRef, const clang::Module *,
                          clang::SrcMgr::CharacteristicKind) override
  {
    if (!file) return;
    if (state.patching && state.rest_read && !state.request.whole) {
      Replace(file, ""); // nothing after the edited file matters to it
      return;
    }
    if (!name.ends_with(REST_SUFFIX)) { GiveText(file); return; }
    if (state.comparing) { GiveText(file); return; } // the changed part of the main file
    std::string path = file->getName().drop_back(strlen(REST_SUFFIX)).str();
    if (state.patching) {
      // A file after the one edited: as it is now, not as it was when this process started.
      std::string real = RealPath(path);
      if (auto text = state.request.texts.find(real); text != state.request.texts.end()) {
        for (const LiveFile &source : state.files) {
          if (!SamePath(source.path, path)) continue;
          // What's before the cut has been read, unless it's another now; then its #includes had better be guarded.
          UZ from = text->second.compare(0, source.preamble_end, source.text, 0, source.preamble_end) == 0 ? source.preamble_end : 0;
          UZ line = 1 + (UZ)std::count(text->second.begin(), text->second.begin() + (IZ)from, '\n');
          Replace(file, "#line " + std::to_string(line) + " \"" + path + "\"\n" + text->second.substr(from));
          break;
        }
      }
      return;
    }
    if (compiler.getDiagnostics().hasErrorOccurred()) return;

    // The templates used so far would be instantiated at the end of the unit, so
    // again for every patch. Now is as good a time (it's what a PCH does).
    if (compiler.hasSema()) {
      compiler.getSema().DefineUsedVTables();
      compiler.getSema().PerformPendingInstantiations();
    }

    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) return;
    clang::IdentifierTable &names = compiler.getPreprocessor().getIdentifierTable();
    // Said before there are two: the one that goes on may be done with the unit before this one gets to it.
    std::string about = path;
    std::vector<std::string> place_words = {"source_location", "__builtin_LINE", "__builtin_source_location"};
    // `Place::current()`, with a name of the project's own for the class. It's too common a word otherwise.
    if (names.find("source_location") != names.end()) place_words.push_back("current");
    const std::vector<std::vector<std::string>> lists = {{"__LINE__"}, {"__COUNTER__"}, place_words, {"always_inline", "__always_inline__"}, {"flatten", "__flatten__"}};
    for (const std::vector<std::string> &words : lists) {
      about += '\0';
      for (const std::string &macro : MacrosWith(words)) about += macro + " ";
    }
    if (about.size() > 60000) about = path + std::string("\0*\0*\0*\0*\0*", 10); // any may be one
    about += '\0';
    if (TellsCallersLine(compiler.getASTContext().getTranslationUnitDecl())) about += 'L';
    CallInliner inliner{compiler.getSourceManager()};
    inliner.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
    if (inliner.found) about += 'I';
    std::string files;
    const clang::SourceManager &sources = compiler.getSourceManager();
    for (auto it = sources.fileinfo_begin(); state.texts && it != sources.fileinfo_end(); ++it) {
      std::string real = PathOf(it->first);
      if (state.texts->contains(real)) files += '\n' + real;
    }
    if (about.size() + files.size() < 60500) about += files;
    SendFd(state.events, pair[1], 'C', about);
    pid_t child = fork();
    if (child == 0) { // goes on through the unit
      prctl(PR_SET_PDEATHSIG, SIGKILL);
      close(pair[0]);
      close(pair[1]);
      return;
    }
    if (child < 0) SendFd(state.events, -1, 'F', "the compiler can't fork");
    // This process stays here for good.
    KeepOnly({pair[0]});
    signal(SIGCHLD, SIG_IGN); // they say themselves how it went
    for (;;) {
      int session = -1;
      if (!ReceiveFd(pair[0], session)) _exit(0);
      double started = NowMs();
      pid_t patcher = fork();
      if (patcher == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        close(pair[0]);
        signal(SIGCHLD, SIG_DFL);
        StartPatch(session, started, path, file);
        return;
      }
      if (patcher < 0) {
        Pack reply;
        reply.Number(0);
        reply.Text("\x01the compiler can't fork");
        reply.Send(session);
      }
      close(session);
    }
  }

  static bool ReceiveFd(int from, int &fd)
  {
    char byte;
    iovec part = {&byte, 1};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
    msghdr msg = {};
    msg.msg_iov = &part;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    ssize_t got;
    do got = recvmsg(from, &msg, MSG_CMSG_CLOEXEC); while (got < 0 && errno == EINTR);
    if (got != 1) return false;
    for (cmsghdr *header = CMSG_FIRSTHDR(&msg); header; header = CMSG_NXTHDR(&msg, header)) {
      if (header->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(header), sizeof(int));
    }
    return fd >= 0;
  }

  void StartPatch(int session, double started, const std::string &path, clang::OptionalFileEntryRef file)
  {
    state.patching = true;
    state.reply = session;
    state.started = started;
    state.times.fork_ms = NowMs() - started;
    Unpack message;
    if (!message.Receive(session)) _exit(0);
    SessionRequest &request = state.request;
    request.path = path;
    request.whole = message.Number();
    request.names_only = message.Number();
    if (message.Number()) { // in_background
      setpriority(PRIO_PROCESS, 0, 10);
      // When it isn't wanted any more it ends at once, not when it next has something to say.
      std::thread([session] {
        pollfd wait = {session, POLLRDHUP, 0};
        while (poll(&wait, 1, -1) <= 0) {}
        _exit(0);
      }).detach();
    }
    request.rest_line = message.Text();
    request.rest = message.Text();
    U64 count = message.Number();
    for (U64 i = 0; i < count; i++) {
      WantedFunction wanted;
      wanted.begin = message.Number();
      wanted.end = message.Number();
      wanted.is_added = message.Number();
      wanted.called = message.Text();
      wanted.is_macro = message.Number();
      wanted.only_if_placed = message.Number();
      // Something before may call it instead of what it calls now, without the file saying its name.
      if (!wanted.called.empty() && compiler.getPreprocessor().getIdentifierTable().find(wanted.called) != compiler.getPreprocessor().getIdentifierTable().end()) {
        FailPatch(state, "\x01`" + wanted.called + "` is a name headers use too");
      }
      request.functions.push_back(std::move(wanted));
    }
    clang::IdentifierTable &names = compiler.getPreprocessor().getIdentifierTable();
    count = message.Number();
    for (U64 i = 0; i < count; i++) {
      UZ begin = message.Number(), end = message.Number();
      // Something before may use it without the file saying its name.
      if (names.find(message.Text()) != names.end()) continue;
      for (UZ at = begin; at < end; at++) {
        if (request.rest[at] != '\n') request.rest[at] = at == begin ? ';' : ' ';
      }
    }
    request.old_text = message.Text();
    request.places_from = message.Number();
    if (!request.old_text.empty()) {
      for (const auto &entry : names) state.names_before.insert(entry.getKey().str());
    }
    count = message.Number();
    for (U64 i = 0; i < count; i++) {
      std::string name = message.Text();
      request.texts.emplace(std::move(name), message.Text());
    }
    for (std::string &name : UnpackList(message)) state.added_symbols.insert(std::move(name));
    for (std::string &name : UnpackList(message)) state.outdated_symbols.insert(std::move(name));
    Replace(file, request.rest_line + request.rest);
  }

  void GiveText(clang::OptionalFileEntryRef file)
  {
    std::string path = PathOf(*file);
    if (path.ends_with(REST_SUFFIX)) path.resize(path.size() - strlen(REST_SUFFIX));
    if (state.comparing) {
      auto changed = state.new_texts->find(path);
      if (changed != state.new_texts->end()) {
        if (!state.split) Split();
        // Once per file: what it was replaced with stays.
        if (!replaced.insert(path).second) return;
        const FileTexts &texts = state.reply == state.after_socket ? *state.new_texts : *state.old_texts;
        if (auto text = texts.find(path); text != texts.end()) Replace(file, text->second);
        return;
      }
    }
    if (!replaced.insert(path).second) return;
    if (state.patching) {
      if (auto text = state.request.texts.find(path); text != state.request.texts.end()) { Replace(file, text->second); return; }
    }
    if (!state.texts) return;
    // The unit's own are in memory already, cut in two.
    if (!state.comparing && std::any_of(state.files.begin(), state.files.end(), [&](const LiveFile &own) { return RealPath(own.path) == path; })) return;
    if (auto text = state.texts->find(path); text != state.texts->end()) {
      compiler.getSourceManager().overrideFileContents(*file, llvm::MemoryBuffer::getMemBuffer(text->second, file->getName()));
    }
  }

  // The first changed file: from here on there are two.
  void Split()
  {
    state.split = true;
    state.times.common_ms = NowMs() - state.started;
    if (state.reply < 0) { state.reply = state.after_socket; return; } // only the new one is wanted
    pid_t child = fork();
    if (child < 0) FailPatch(state, "\x01the compiler can't fork");
    if (child == 0) {
      close(state.reply);
      state.reply = state.after_socket;
    } else {
      close(state.after_socket);
      state.after_socket = -2;
    }
  }

  void FileChanged(clang::SourceLocation at, FileChangeReason reason, clang::SrcMgr::CharacteristicKind, clang::FileID left) override
  {
    if (!state.patching || state.request.whole) return;
    if (reason == EnterFile && state.rest_id.isInvalid()) state.rest_id = compiler.getSourceManager().getFileID(at);
    // The edited file has been read: of the templates it used, only those the program
    // doesn't have need instantiating.
    if (reason != ExitFile || left != state.rest_id || !compiler.hasSema()) return;
    state.rest_read = true;
    auto &pending = compiler.getSema().PendingInstantiations;
    std::erase_if(pending, [&](const auto &entry) {
      const auto *function = llvm::dyn_cast<clang::FunctionDecl>(entry.first);
      return function && !function->isConstexpr() && state.symbols->Has(function);
    });
  }
};

struct PatchAction : clang::ASTFrontendAction
{
  UnitState &state;
  llvm::LLVMContext &context;

  PatchAction(UnitState &unit, llvm::LLVMContext &llvm) : state(unit), context(llvm) {}

  bool BeginSourceFileAction(clang::CompilerInstance &compiler) override
  {
    compiler.getPreprocessor().addPPCallbacks(std::make_unique<CheckpointHook>(state, compiler));
    return true;
  }

  std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(clang::CompilerInstance &compiler, llvm::StringRef) override
  {
    return std::make_unique<PatchConsumer>(state, compiler, context);
  }

  void ExecuteAction() override
  {
    // Not any earlier: before C++20, clang doesn't declare its builtins to a context
    // that has an external source by then (it takes it for a precompiled header).
    getCompilerInstance().getASTContext().setExternalSource(state.symbols); // which owns it from here on
    clang::ASTFrontendAction::ExecuteAction();
  }
};

// The compiler process: parses the unit, leaving checkpoints, or to compare two versions of
// it. A patch ends in PatchConsumer::HandleTranslationUnit, unless there are errors.
[[noreturn]] void RunUnit(const UnitRequest &unit, UnitState &state, UZ main_split)
{
  if (chdir(unit.command.directory.c_str()) != 0) _exit(1);
  state.files = unit.files;
  state.texts = unit.texts;
  state.has_symbol = &unit.has_symbol;

  auto fail = [&](std::string_view why) {
    if (state.comparing && !state.split && state.after_socket >= 0) { // for both
      Pack reply;
      reply.Number(0);
      reply.Text(why);
      reply.Send(state.after_socket);
    }
    if (state.reply >= 0) FailPatch(state, why);
    if (state.events >= 0) SendFd(state.events, -1, 'F', why.substr(0, 4000));
    _exit(1);
  };

  ErrorSink sink(state);
  llvm::IntrusiveRefCntPtr<clang::DiagnosticsEngine> diags =
    clang::CompilerInstance::createDiagnostics(new clang::DiagnosticOptions, &sink, false);

  std::vector<const char *> args;
  for (UZ i = 0; i < unit.command.args.size(); i++) args.push_back(unit.command.args[i].c_str());
  clang::CreateInvocationOptions options;
  options.Diags = diags;
  std::shared_ptr<clang::CompilerInvocation> invocation = clang::createInvocation(args, options);
  if (!invocation) fail(state.errors.empty() ? "clang doesn't accept the compile command" : state.errors);
  invocation->getFrontendOpts().SkipFunctionBodies = !state.comparing;
  // Fixed for the whole unit: the generator reads it once, at the start.
  if (!unit.full_debug_info) invocation->getCodeGenOpts().setDebugInfo(llvm::codegenoptions::DebugLineTablesOnly);
  invocation->getDiagnosticOpts().Warnings.clear();
  invocation->getDiagnosticOpts().IgnoreWarnings = true;

  // Each file, cut in two: at the end of its #includes, or, to compare, where the versions part.
  auto overlay = llvm::makeIntrusiveRefCnt<llvm::vfs::OverlayFileSystem>(llvm::vfs::getRealFileSystem());
  auto memory = llvm::makeIntrusiveRefCnt<llvm::vfs::InMemoryFileSystem>();
  memory->setCurrentWorkingDirectory(unit.command.directory);
  auto cut = [&](const LiveFile &file, UZ end) {
    UZ lines = 1 + (UZ)std::count(file.text.begin(), file.text.begin() + (IZ)end, '\n');
    std::string rest_name = file.path + REST_SUFFIX;
    std::string base = std::filesystem::path(rest_name).filename().string();
    // The parser reads one token past a declaration to end it. Without something in between that would be the
    // #include, and the checkpoint would come before the headers' last declaration is there.
    memory->addFile(file.path, 0, llvm::MemoryBuffer::getMemBufferCopy(file.text.substr(0, end) + (end && file.text[end - 1] != '\n' ? "\n" : "") + "extern \"C\" {}\n#include \"" + base + "\"\n"));
    memory->addFile(rest_name, 0, llvm::MemoryBuffer::getMemBufferCopy("#line " + std::to_string(lines) + " \"" + file.path + "\"\n" + file.text.substr(end)));
  };
  FileTexts old_main, new_main;
  if (!state.comparing) {
    for (const LiveFile &file : unit.files) cut(file, file.preamble_end);
  } else if (std::string main = RealPath(unit.command.file); state.new_texts->contains(main)) {
    // Its changed part goes by its own name, so by that of the whole.
    old_main = *state.old_texts;
    new_main = *state.new_texts;
    cut(unit.files[0], main_split);
    std::string line = "#line " + std::to_string(1 + std::count(unit.files[0].text.begin(), unit.files[0].text.begin() + (IZ)main_split, '\n')) + " \"" + unit.files[0].path + "\"\n";
    for (FileTexts *texts : {&old_main, &new_main}) {
      if (auto text = texts->find(main); text != texts->end()) text->second = line + text->second.substr(main_split);
    }
    // The in-memory file has no real path: it's looked up as it's named.
    std::string named = (std::filesystem::path(unit.command.directory) / unit.files[0].path).lexically_normal().string();
    if (named != main) { old_main[named] = old_main[main]; new_main[named] = new_main[main]; }
    state.old_texts = &old_main;
    state.new_texts = &new_main;
  } else {
    memory->addFile(unit.files[0].path, 0, llvm::MemoryBuffer::getMemBuffer(unit.files[0].text));
  }
  overlay->pushOverlay(memory);

  clang::CompilerInstance compiler;
  compiler.setInvocation(invocation);
  compiler.setDiagnostics(diags.get());
  compiler.createFileManager(overlay);

  if (getenv("REDACTOR_LIVE_TRACE")) llvm::timeTraceProfilerInitialize(50, "redactor-live");
  llvm::LLVMContext context;
  PatchAction action(state, context);
  bool ok = compiler.ExecuteAction(action);
  if (!state.patching && ok && !diags->hasErrorOccurred()) {
    SendFd(state.events, -1, 'D', "");
    _exit(0);
  }
  fail(state.errors.empty() ? "it doesn't compile" : state.errors);
  _exit(1);
}

} // namespace

std::string RealPath(const std::string &path)
{
  std::error_code ignored;
  std::filesystem::path full = std::filesystem::weakly_canonical(path, ignored);
  return ignored ? std::filesystem::path(path).lexically_normal().string() : full.string();
}

std::string Demangle(std::string_view name) { return llvm::demangle(name); }

void InitCompiler()
{
  if (getenv("REDACTOR_LIVE_TRACE")) llvm::sys::PrintStackTraceOnErrorSignal("redactor-live");
  llvm::InitializeNativeTarget();
  llvm::InitializeNativeTargetAsmPrinter();
  llvm::InitializeNativeTargetAsmParser();
}

bool LoadCompileCommands(const std::string &build_dir, std::vector<CompileCommand> &out, std::string &error)
{
  auto database = clang::tooling::JSONCompilationDatabase::loadFromFile(
    build_dir + "/compile_commands.json", error, clang::tooling::JSONCommandLineSyntax::AutoDetect);
  if (!database) return false;
  for (const clang::tooling::CompileCommand &command : database->getAllCompileCommands()) {
    auto absolute = [&](const std::string &path) {
      return path.empty() ? path : (std::filesystem::path(command.Directory) / path).lexically_normal().string();
    };
    out.push_back({command.Directory, absolute(command.Filename), command.Filename, absolute(command.Output), command.CommandLine});
  }
  return true;
}

// ---- The engine's side -------------------------------------------------------------

CompileSession::~CompileSession()
{
  if (socket >= 0) close(socket); // which ends its process, if it hasn't
}

CompileSession &CompileSession::operator=(CompileSession &&other) noexcept
{
  if (this == &other) return *this;
  if (socket >= 0) close(socket);
  socket = other.socket;
  other.socket = -1;
  return *this;
}

bool CompileSession::Ready() const
{
  pollfd wait = {socket, POLLIN, 0};
  return socket >= 0 && poll(&wait, 1, 0) > 0;
}

static bool NextMessage(int socket, Unpack &message, PatchResult &result)
{
  result.ok = false;
  if (socket < 0 || !message.Receive(socket)) {
    result.errors = "the live compiler crashed on this edit";
    result.unsupported = true;
    return false;
  }
  if (message.Number() != 0) return true;
  result.errors = message.Text();
  result.unaffected = result.errors == "\x02";
  if (result.errors.starts_with('\x01')) {
    result.errors.erase(0, 1);
    result.unsupported = true;
  }
  return false;
}

bool CompileSession::ReadNames(UnitSummary &out, PatchResult &result)
{
  Unpack message;
  if (!NextMessage(socket, message, result)) return false;
  UnpackNames(message, out);
  result.times.front_ms = message.Real();
  result.times.common_ms = message.Real();
  return true;
}

void CompileSession::SendIds(const std::vector<std::string> &ids)
{
  Pack message;
  PackList(message, ids);
  message.Send(socket);
}

bool CompileSession::ReadSummary(UnitSummary &out, PatchResult &result)
{
  Unpack message;
  if (!NextMessage(socket, message, result)) return false;
  out = {};
  UnpackNames(message, out);
  result.times.code_ms = message.Real();
  result.times.summary_ms = message.Real();
  if (message.at < message.bytes.size()) UnpackCode(message, out);
  return true;
}

void CompileSession::SendCut(const ModuleCut &cut)
{
  Pack message;
  PackList(message, {cut.keep.begin(), cut.keep.end()});
  PackList(message, cut.constructors);
  message.Send(socket);
}

PatchResult CompileSession::ReadObject()
{
  PatchResult result;
  Unpack message;
  if (!NextMessage(socket, message, result)) return result;
  result.ok = true;
  result.object = message.Text();
  result.functions = UnpackList(message);
  result.locals = UnpackList(message);
  result.constructors = UnpackList(message);
  result.skipped = UnpackList(message);
  result.times.fork_ms = message.Real();
  result.times.front_ms = message.Real();
  result.times.back_ms = message.Real();
  return result;
}

CompilerUnit::~CompilerUnit()
{
  for (Checkpoint &checkpoint : checkpoints) close(checkpoint.fd); // which ends its process
  if (events >= 0) close(events);
  if (leader > 0) {
    kill(leader, SIGKILL);
    waitpid(leader, nullptr, 0);
  }
}

bool CompilerUnit::Start(const UnitRequest &request, std::string &error)
{
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) != 0) {
    error = "can't make a socket";
    return false;
  }
  pid_t child = fork();
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    KeepOnly({pair[1]});
    UnitState state;
    state.events = pair[1];
    RunUnit(request, state, 0);
  }
  close(pair[1]);
  events = pair[0];
  leader = child;
  if (child < 0) error = "can't start a compiler process";
  return child > 0;
}

bool CompilerUnit::ReadEvent(std::string &error)
{
  std::string buffer(65536, '\0');
  iovec part = {buffer.data(), buffer.size()};
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
  msghdr msg = {};
  msg.msg_iov = &part;
  msg.msg_iovlen = 1;
  msg.msg_control = control;
  msg.msg_controllen = sizeof control;
  ssize_t got;
  do got = recvmsg(events, &msg, MSG_CMSG_CLOEXEC); while (got < 0 && errno == EINTR);
  if (got < 5) {
    finished = true;
    if (failure.empty()) failure = "the compiler process ended";
    error = failure;
    return false;
  }
  std::string text = buffer.substr(5, (UZ)got - 5);
  if (buffer[0] == 'D') finished = true;
  if (buffer[0] == 'F') { finished = true; failure = text; }
  if (buffer[0] == 'C') {
    Checkpoint checkpoint;
    auto words = [&](UZ from, UZ to) {
      std::vector<std::string> list;
      for (UZ at = from; at < to;) {
        UZ space = std::min(text.find(' ', at), to);
        if (space > at) list.push_back(text.substr(at, space - at));
        at = space + 1;
      }
      return list;
    };
    UZ at = text.find('\0');
    checkpoint.path = text.substr(0, at);
    for (auto *list : {&checkpoint.line_macros, &checkpoint.counter_macros, &checkpoint.place_words, &checkpoint.inline_words, &checkpoint.flatten_words}) {
      if (at == std::string::npos) break;
      UZ next = text.find('\0', at + 1);
      *list = words(at + 1, std::min(next, text.size()));
      at = next;
    }
    if (at != std::string::npos) {
      UZ file = std::min(text.find('\n', at), text.size());
      std::string_view flags = std::string_view(text).substr(at, file - at);
      checkpoint.tells_callers_line = flags.find('L') != std::string_view::npos;
      checkpoint.inlines_calls = flags.find('I') != std::string_view::npos;
      while (file < text.size()) {
        UZ end = std::min(text.find('\n', file + 1), text.size());
        checkpoint.files.insert(text.substr(file + 1, end - file - 1));
        file = end;
      }
    }
    for (cmsghdr *header = CMSG_FIRSTHDR(&msg); header; header = CMSG_NXTHDR(&msg, header)) {
      if (header->cmsg_type == SCM_RIGHTS) memcpy(&checkpoint.fd, CMSG_DATA(header), sizeof(int));
    }
    checkpoints.push_back(std::move(checkpoint));
  }
  return true;
}

const CompilerUnit::Checkpoint *CompilerUnit::WaitFor(const std::string &path, std::string &error)
{
  for (;;) {
    for (const Checkpoint &checkpoint : checkpoints) {
      if (SamePath(checkpoint.path, path)) return &checkpoint;
    }
    if (finished) {
      error = failure.empty() ? path + " isn't part of this unit" : failure;
      return nullptr;
    }
    if (!ReadEvent(error)) return nullptr;
  }
}

CompileSession CompilerUnit::Compile(const SessionRequest &request)
{
  std::string ignored;
  const Checkpoint *checkpoint = WaitFor(request.path, ignored);
  int pair[2];
  if (!checkpoint || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) return {};
  char byte = 'S';
  iovec part = {&byte, 1};
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
  msghdr msg = {};
  msg.msg_iov = &part;
  msg.msg_iovlen = 1;
  msg.msg_control = control;
  msg.msg_controllen = sizeof control;
  cmsghdr *header = CMSG_FIRSTHDR(&msg);
  header->cmsg_level = SOL_SOCKET;
  header->cmsg_type = SCM_RIGHTS;
  header->cmsg_len = CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(header), &pair[1], sizeof(int));
  bool sent = sendmsg(checkpoint->fd, &msg, MSG_NOSIGNAL) == 1;
  close(pair[1]);
  CompileSession session(pair[0]);
  if (!sent) return {};
  Pack message;
  message.Number(request.whole);
  message.Number(request.names_only);
  message.Number(request.in_background);
  message.Text(request.rest_line);
  message.Text(request.rest);
  message.Number(request.functions.size());
  for (const WantedFunction &wanted : request.functions) {
    message.Number(wanted.begin);
    message.Number(wanted.end);
    message.Number(wanted.is_added);
    message.Text(wanted.called);
    message.Number(wanted.is_macro);
    message.Number(wanted.only_if_placed);
  }
  message.Number(request.unneeded.size());
  for (const UnneededBody &body : request.unneeded) {
    message.Number(body.begin);
    message.Number(body.end);
    message.Text(body.name);
  }
  message.Text(request.old_text);
  message.Number(request.places_from);
  PackTexts(message, request.texts);
  PackList(message, request.added_symbols);
  PackList(message, request.outdated_symbols);
  if (!message.Send(pair[0])) return {};
  return session;
}

UnitComparison::~UnitComparison()
{
  if (leader > 0) {
    // Its other half ends when it finds its socket closed.
    kill(leader, SIGKILL);
    waitpid(leader, nullptr, 0);
  }
}

bool UnitComparison::Start(const UnitRequest &request, const FileTexts &old_texts, const FileTexts &new_texts, UZ main_split, bool want_before, std::string &error)
{
  int old_pair[2] = {-1, -1}, new_pair[2];
  if ((want_before && socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, old_pair) != 0) || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, new_pair) != 0) {
    error = "can't make a socket";
    return false;
  }
  pid_t child = fork();
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    KeepOnly({want_before ? old_pair[1] : new_pair[1], new_pair[1]});
    signal(SIGCHLD, SIG_IGN);
    UnitState state;
    state.comparing = true;
    state.patching = true;
    state.started = NowMs();
    state.request.whole = true;
    state.reply = want_before ? old_pair[1] : -1;
    state.after_socket = new_pair[1];
    state.old_texts = &old_texts;
    state.new_texts = &new_texts;
    RunUnit(request, state, main_split);
  }
  if (want_before) {
    close(old_pair[1]);
    before = CompileSession(old_pair[0]);
  }
  close(new_pair[1]);
  after = CompileSession(new_pair[0]);
  leader = child;
  if (child < 0) error = "can't start a compiler process";
  return child > 0;
}
