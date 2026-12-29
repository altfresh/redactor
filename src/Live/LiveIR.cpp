#include "LiveIR.hpp"

#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/DenseSet.h>
#include <llvm/ADT/STLExtras.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/InlineAsm.h>
#include <llvm/IR/InstrTypes.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Operator.h>

#include <algorithm>

namespace
{

// Names clang makes up and numbers as they come: they say nothing, their contents do.
bool IsNumbered(const llvm::GlobalValue &value)
{
  if (!value.hasName() || value.hasPrivateLinkage()) return true;
  if (!value.hasLocalLinkage()) return false;
  llvm::StringRef name = value.getName();
  return name.starts_with("__cxx_global_") || name.starts_with("_GLOBAL__") || name.starts_with(".") || name.starts_with("__const.") ||
         name.starts_with("__tls_init") || (!name.starts_with("_Z") && name.contains('.'));
}

struct Hasher
{
  U64 state = 0xcbf29ce484222325ull;
  void Number(U64 value)
  {
    state = (state ^ value) * 0x9e3779b97f4a7c15ull;
    state ^= state >> 32;
  }
  void Text(llvm::StringRef text)
  {
    Number(text.size());
    U64 word = 0;
    int have = 0;
    for (char c : text) {
      word = word << 8 | (U8)c;
      if (++have == 8) { Number(word); word = 0; have = 0; }
    }
    Number(word);
  }
};

struct ModuleHasher
{
  llvm::Module &module;
  llvm::DenseMap<const llvm::Type *, U64> types;
  llvm::DenseMap<const llvm::Constant *, U64> constants;
  llvm::DenseMap<const llvm::GlobalValue *, U64> contents; // of numbered ones
  llvm::DenseMap<const void *, U64> attributes;
  explicit ModuleHasher(llvm::Module &of) : module(of) {}

  // Lines that count as being the first one, for hashes that shouldn't tell where a thing is.
  U64 lines_from = 1, lines_to = 0;

  U64 Type(const llvm::Type *type)
  {
    auto found = types.find(type);
    if (found != types.end()) return found->second;
    Hasher hash;
    hash.Number(type->getTypeID());
    if (const auto *integer = llvm::dyn_cast<llvm::IntegerType>(type)) hash.Number(integer->getBitWidth());
    if (const auto *pointer = llvm::dyn_cast<llvm::PointerType>(type)) hash.Number(pointer->getAddressSpace());
    if (const auto *array = llvm::dyn_cast<llvm::ArrayType>(type)) hash.Number(array->getNumElements());
    if (const auto *vector = llvm::dyn_cast<llvm::VectorType>(type)) {
      hash.Number(vector->getElementCount().getKnownMinValue());
      hash.Number(vector->getElementCount().isScalable());
    }
    if (const auto *function = llvm::dyn_cast<llvm::FunctionType>(type)) hash.Number(function->isVarArg());
    if (const auto *record = llvm::dyn_cast<llvm::StructType>(type)) { // not its name, which is numbered too
      hash.Number(record->isPacked());
      hash.Number(record->isOpaque());
    }
    hash.Number(type->getNumContainedTypes());
    for (const llvm::Type *inner : type->subtypes()) hash.Number(Type(inner));
    return types[type] = hash.state;
  }

  U64 Attributes(const llvm::AttributeList &list)
  {
    auto found = attributes.find(list.getRawPointer());
    if (found != attributes.end()) return found->second;
    Hasher hash;
    for (unsigned index : list.indexes()) {
      hash.Number(index);
      for (llvm::Attribute attribute : list.getAttributes(index)) {
        if (attribute.isStringAttribute()) {
          hash.Text(attribute.getKindAsString());
          hash.Text(attribute.getValueAsString());
          continue;
        }
        hash.Number(attribute.getKindAsEnum());
        if (attribute.isIntAttribute()) hash.Number(attribute.getValueAsInt());
        if (attribute.isTypeAttribute() && attribute.getValueAsType()) hash.Number(Type(attribute.getValueAsType()));
      }
    }
    return attributes[list.getRawPointer()] = hash.state;
  }

  // A reference to it. Named things are who they are; what they contain is compared on its own.
  U64 Global(const llvm::GlobalValue &value)
  {
    if (IsNumbered(value)) return Contents(value);
    Hasher hash;
    hash.Text(value.getName());
    hash.Number(Type(value.getValueType()));
    const auto *function = llvm::dyn_cast<llvm::Function>(&value);
    if (function && function->hasFnAttribute(llvm::Attribute::AlwaysInline)) hash.Number(Contents(value)); // its callers have a copy
    return hash.state;
  }

  U64 Contents(const llvm::GlobalValue &value)
  {
    auto [entry, fresh] = contents.try_emplace(&value, 0x1234); // what one that refers to itself finds
    if (!fresh) return entry->second;
    U64 hash = 0;
    if (const auto *function = llvm::dyn_cast<llvm::Function>(&value)) hash = Function(*function);
    else if (const auto *variable = llvm::dyn_cast<llvm::GlobalVariable>(&value)) hash = Variable(*variable);
    else if (const auto *alias = llvm::dyn_cast<llvm::GlobalAlias>(&value)) hash = Constant(alias->getAliasee());
    contents[&value] = hash;
    return hash;
  }

  U64 Variable(const llvm::GlobalVariable &variable)
  {
    Hasher hash;
    hash.Number(Type(variable.getValueType()));
    hash.Number(variable.isConstant());
    hash.Number(variable.getAlign() ? variable.getAlign()->value() : 0);
    hash.Number(variable.isThreadLocal());
    hash.Text(variable.getSection());
    hash.Number(variable.hasInitializer() ? Constant(variable.getInitializer()) : 1);
    return hash.state;
  }

  U64 Constant(const llvm::Constant *constant)
  {
    if (const auto *global = llvm::dyn_cast<llvm::GlobalValue>(constant)) return Global(*global);
    bool line = false;
    if (const auto *integer = llvm::dyn_cast<llvm::ConstantInt>(constant)) {
      if (integer->getBitWidth() <= 64 && integer->getBitWidth() >= 16) {
        line = integer->getZExtValue() >= lines_from && integer->getZExtValue() <= lines_to;
      }
    } else if (auto found = constants.find(constant); found != constants.end()) {
      return found->second;
    }
    Hasher hash;
    hash.Number(constant->getValueID());
    hash.Number(Type(constant->getType()));
    hash.Number(constant->getRawSubclassOptionalData());
    if (const auto *integer = llvm::dyn_cast<llvm::ConstantInt>(constant)) {
      if (line) {
        hash.Number(0x11e);
        hash.Number(integer->getZExtValue() - lines_from);
      } else {
        for (unsigned i = 0; i < integer->getValue().getNumWords(); i++) hash.Number(integer->getValue().getRawData()[i]);
      }
      return hash.state;
    }
    if (const auto *real = llvm::dyn_cast<llvm::ConstantFP>(constant)) {
      llvm::APInt bits = real->getValueAPF().bitcastToAPInt();
      for (unsigned i = 0; i < bits.getNumWords(); i++) hash.Number(bits.getRawData()[i]);
    }
    if (const auto *data = llvm::dyn_cast<llvm::ConstantDataSequential>(constant)) hash.Text(data->getRawDataValues());
    if (const auto *expression = llvm::dyn_cast<llvm::ConstantExpr>(constant)) {
      hash.Number(expression->getOpcode());
      if (expression->isCompare()) hash.Number(expression->getPredicate());
      if (const auto *gep = llvm::dyn_cast<llvm::GEPOperator>(expression)) hash.Number(Type(gep->getSourceElementType()));
    }
    if (const auto *block = llvm::dyn_cast<llvm::BlockAddress>(constant)) {
      hash.Text(block->getFunction()->getName());
      hash.Number((U64)std::distance(block->getFunction()->begin(), block->getBasicBlock()->getIterator()));
      return constants[constant] = hash.state;
    }
    hash.Number(constant->getNumOperands());
    for (const llvm::Use &operand : constant->operands()) {
      if (const auto *inner = llvm::dyn_cast<llvm::Constant>(operand.get())) hash.Number(Constant(inner));
    }
    if (lines_from > lines_to) constants[constant] = hash.state;
    return hash.state;
  }

  U64 Meta(const llvm::Metadata *metadata)
  {
    Hasher hash;
    if (const auto *text = llvm::dyn_cast<llvm::MDString>(metadata)) hash.Text(text->getString());
    else if (const auto *value = llvm::dyn_cast<llvm::ConstantAsMetadata>(metadata)) hash.Number(Constant(value->getValue()));
    else if (const auto *node = llvm::dyn_cast<llvm::MDTuple>(metadata)) {
      for (const llvm::MDOperand &operand : node->operands()) hash.Number(operand && operand.get() != metadata ? Meta(operand.get()) : 0);
    }
    return hash.state;
  }

  U64 Function(const llvm::Function &function)
  {
    Hasher hash;
    hash.Number(Type(function.getFunctionType()));
    hash.Number(Attributes(function.getAttributes()));
    hash.Number(function.getCallingConv());
    hash.Text(function.getSection());
    if (function.isDeclaration()) { hash.Text(function.getName()); return hash.state; }
    hash.Number(function.hasPersonalityFn() ? Constant(function.getPersonalityFn()) : 0);

    llvm::DenseMap<const llvm::Value *, U64> numbers;
    for (const llvm::Argument &argument : function.args()) numbers[&argument] = numbers.size();
    for (const llvm::BasicBlock &block : function) {
      numbers[&block] = numbers.size();
      for (const llvm::Instruction &instruction : block) {
        if (!llvm::isa<llvm::DbgInfoIntrinsic>(instruction)) numbers[&instruction] = numbers.size();
      }
    }
    auto operand = [&](const llvm::Value *value) {
      if (const auto *constant = llvm::dyn_cast<llvm::Constant>(value)) { hash.Number(1); hash.Number(Constant(constant)); }
      else if (const auto *code = llvm::dyn_cast<llvm::InlineAsm>(value)) {
        hash.Number(2);
        hash.Text(code->getAsmString());
        hash.Text(code->getConstraintString());
        hash.Number(code->hasSideEffects() * 4u + code->isAlignStack() * 2u + code->canThrow());
        hash.Number(code->getDialect());
      } else if (const auto *metadata = llvm::dyn_cast<llvm::MetadataAsValue>(value)) { hash.Number(3); hash.Number(Meta(metadata->getMetadata())); }
      else { hash.Number(4); hash.Number(numbers.lookup(value)); }
    };
    for (const llvm::BasicBlock &block : function) {
      hash.Number(0xb10c);
      for (const llvm::Instruction &instruction : block) {
        if (llvm::isa<llvm::DbgInfoIntrinsic>(instruction)) continue;
        hash.Number(instruction.getOpcode());
        hash.Number(Type(instruction.getType()));
        hash.Number(instruction.getRawSubclassOptionalData());
        hash.Number(instruction.getNumOperands());
        for (const llvm::Use &use : instruction.operands()) operand(use.get());
        Details(hash, instruction, numbers);
      }
    }
    return hash.state;
  }

  // What isn't an operand.
  void Details(Hasher &hash, const llvm::Instruction &instruction, const llvm::DenseMap<const llvm::Value *, U64> &numbers)
  {
    if (const auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(&instruction)) {
      hash.Number(Type(alloca->getAllocatedType()));
      hash.Number(alloca->getAlign().value());
    } else if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction)) {
      hash.Number(load->getAlign().value() * 2 + load->isVolatile());
      hash.Number((U64)load->getOrdering() << 8 | load->getSyncScopeID());
    } else if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction)) {
      hash.Number(store->getAlign().value() * 2 + store->isVolatile());
      hash.Number((U64)store->getOrdering() << 8 | store->getSyncScopeID());
    } else if (const auto *compare = llvm::dyn_cast<llvm::CmpInst>(&instruction)) {
      hash.Number(compare->getPredicate());
    } else if (const auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction)) {
      hash.Number(Type(call->getFunctionType()));
      hash.Number(Attributes(call->getAttributes()));
      hash.Number(call->getCallingConv());
      if (const auto *plain = llvm::dyn_cast<llvm::CallInst>(call)) hash.Number(plain->getTailCallKind());
      const llvm::Function *callee = call->getCalledFunction();
      if (callee && call->getAttributes().hasFnAttr(llvm::Attribute::AlwaysInline)) hash.Number(Contents(*callee)); // in a function that is `flatten`
      hash.Number(call->getNumOperandBundles());
      for (unsigned i = 0; i < call->getNumOperandBundles(); i++) hash.Text(call->getOperandBundleAt(i).getTagName());
    } else if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(&instruction)) {
      hash.Number(Type(gep->getSourceElementType()));
    } else if (const auto *extract = llvm::dyn_cast<llvm::ExtractValueInst>(&instruction)) {
      for (unsigned index : extract->indices()) hash.Number(index);
    } else if (const auto *insert = llvm::dyn_cast<llvm::InsertValueInst>(&instruction)) {
      for (unsigned index : insert->indices()) hash.Number(index);
    } else if (const auto *shuffle = llvm::dyn_cast<llvm::ShuffleVectorInst>(&instruction)) {
      for (int index : shuffle->getShuffleMask()) hash.Number((U64)index);
    } else if (const auto *update = llvm::dyn_cast<llvm::AtomicRMWInst>(&instruction)) {
      hash.Number(update->getOperation());
      hash.Number((U64)update->getOrdering() << 8 | update->getSyncScopeID());
      hash.Number(update->getAlign().value() * 2 + update->isVolatile());
    } else if (const auto *exchange = llvm::dyn_cast<llvm::AtomicCmpXchgInst>(&instruction)) {
      hash.Number((U64)exchange->getSuccessOrdering() << 16 | (U64)exchange->getFailureOrdering() << 8 | exchange->getSyncScopeID());
      hash.Number(exchange->getAlign().value() * 4 + exchange->isVolatile() * 2u + exchange->isWeak());
    } else if (const auto *fence = llvm::dyn_cast<llvm::FenceInst>(&instruction)) {
      hash.Number((U64)fence->getOrdering() << 8 | fence->getSyncScopeID());
    } else if (const auto *pad = llvm::dyn_cast<llvm::LandingPadInst>(&instruction)) {
      hash.Number(pad->isCleanup());
      for (unsigned i = 0; i < pad->getNumClauses(); i++) hash.Number(pad->isCatch(i));
    } else if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(&instruction)) {
      for (const llvm::BasicBlock *block : phi->blocks()) hash.Number(numbers.lookup(block));
    }
  }
};

bool IsInitFunction(const llvm::Function &function)
{
  return function.hasLocalLinkage() && function.getName().starts_with("__cxx_global_var_init");
}

// Whether only init functions refer to it.
bool OnlyInitialized(const llvm::GlobalVariable &variable)
{
  llvm::SmallVector<const llvm::User *, 8> users(variable.user_begin(), variable.user_end());
  llvm::SmallPtrSet<const llvm::User *, 8> seen;
  while (!users.empty()) {
    const llvm::User *user = users.pop_back_val();
    if (!seen.insert(user).second) continue;
    if (const auto *instruction = llvm::dyn_cast<llvm::Instruction>(user)) {
      if (!IsInitFunction(*instruction->getFunction()) && !instruction->getFunction()->getName().starts_with("__cxx_global_array_dtor")) return false;
    } else if (llvm::isa<llvm::GlobalValue>(user)) {
      if (!user->getName().starts_with("llvm.")) return false;
    } else {
      users.append(user->user_begin(), user->user_end());
    }
  }
  return true;
}

LiveLinkage LinkageOf(const llvm::GlobalValue &value)
{
  if (value.hasLocalLinkage()) return LiveLinkage::LOCAL;
  return value.isWeakForLinker() ? LiveLinkage::SHARED : LiveLinkage::STRONG;
}

} // namespace

void SummarizeModule(llvm::Module &module, UnitSummary &out, std::vector<InitFunction> &init_functions)
{
  ModuleHasher hasher(module);
  // With only line tables, what initializes a variable has no line of its own: its first instruction does.
  auto first_place = [](const llvm::Function &function) -> const llvm::DILocation * {
    for (const llvm::BasicBlock &block : function) {
      for (const llvm::Instruction &instruction : block) {
        if (const llvm::DILocation *at = instruction.getDebugLoc().get(); at && at->getLine()) return at;
      }
    }
    return nullptr;
  };
  auto lines_of = [&](const llvm::Function &function, U64 &from, U64 &to) {
    from = function.getSubprogram() ? function.getSubprogram()->getLine() : 0;
    if (const llvm::DILocation *at = from ? nullptr : first_place(function)) from = at->getLine();
    to = from;
    for (const llvm::BasicBlock &block : function) {
      for (const llvm::Instruction &instruction : block) {
        if (const llvm::DebugLoc &at = instruction.getDebugLoc()) to = std::max<U64>(to, at.getLine());
      }
    }
    if (from == 0) { from = 1; to = 0; }
  };

  for (const llvm::Function &function : module) {
    if (function.isDeclaration()) {
      if (!function.isIntrinsic() && !function.use_empty()) out.referenced.push_back(function.getName().str());
      continue;
    }
    if (IsInitFunction(function)) {
      InitFunction init;
      init.name = function.getName().str();
      if (const llvm::DILocation *at = first_place(function)) {
        init.file = at->getFilename().str();
        init.line = at->getLine();
      }
      ModuleHasher moved(module);
      lines_of(function, moved.lines_from, moved.lines_to);
      init.hash = moved.Function(function) | 1;
      init_functions.push_back(std::move(init));
      continue;
    }
    if (IsNumbered(function)) continue;
    FunctionInfo info;
    info.name = function.getName().str();
    info.linkage = LinkageOf(function);
    Hasher type;
    type.Number(hasher.Type(function.getFunctionType()));
    for (const llvm::Argument &argument : function.args()) {
      for (llvm::Attribute::AttrKind kind : {llvm::Attribute::StructRet, llvm::Attribute::ByVal}) {
        llvm::Attribute attribute = argument.getAttribute(kind);
        type.Number(attribute.isValid() ? hasher.Type(attribute.getValueAsType()) : 0);
      }
    }
    info.type = type.state;
    info.hash = hasher.Function(function);
    if (info.name == "main") {
      ModuleHasher moved(module);
      lines_of(function, moved.lines_from, moved.lines_to);
      info.loose = moved.Function(function);
    }
    out.functions.push_back(std::move(info));
  }
  for (const llvm::GlobalAlias &alias : module.aliases()) {
    FunctionInfo info;
    info.name = alias.getName().str();
    info.linkage = LinkageOf(alias);
    info.type = hasher.Type(alias.getValueType());
    if (const llvm::GlobalObject *target = alias.getAliaseeObject()) info.alias_of = target->getName().str();
    out.functions.push_back(std::move(info));
  }
  Hasher startup;
  startup.Text(module.getModuleInlineAsm());
  if (const llvm::GlobalVariable *list = module.getGlobalVariable("llvm.global_ctors")) {
    if (const auto *entries = llvm::dyn_cast<llvm::ConstantArray>(list->getInitializer())) {
      for (const llvm::Use &entry : entries->operands()) {
        const auto *fields = llvm::cast<llvm::ConstantStruct>(entry.get());
        const auto *function = llvm::dyn_cast<llvm::Function>(fields->getOperand(1)->stripPointerCasts());
        if (function && !IsNumbered(*function)) startup.Text(function->getName());
      }
    }
  }
  for (const llvm::GlobalVariable &variable : module.globals()) {
    llvm::StringRef name = variable.getName();
    if (name.starts_with("llvm.")) continue;
    if (variable.isDeclaration()) {
      if (!variable.use_empty()) out.referenced.push_back(name.str());
      continue;
    }
    if (IsNumbered(variable) || name.starts_with("_ZGV") || name.starts_with("DW.ref.")) continue;
    VariableInfo info;
    info.name = name.str();
    info.linkage = LinkageOf(variable);
    info.size = module.getDataLayout().getTypeAllocSize(variable.getValueType());
    info.type = hasher.Type(variable.getValueType());
    info.init = hasher.Constant(variable.getInitializer());
    info.constant = variable.isConstant();
    info.is_thread_local = variable.isThreadLocal();
    info.in_function = name.starts_with("_ZZ");
    info.never_used = OnlyInitialized(variable);
    out.variables.push_back(std::move(info));
  }
  out.startup = startup.state;
}

void DropUnused(llvm::Module &module)
{
  for (bool again = true; again;) {
    again = false;
    for (llvm::GlobalVariable &variable : llvm::make_early_inc_range(module.globals())) {
      variable.removeDeadConstantUsers();
      if (!variable.use_empty() || variable.getName().starts_with("llvm.")) continue;
      if (!variable.isDeclaration() && !IsNumbered(variable)) continue;
      variable.eraseFromParent();
      again = true;
    }
    for (llvm::Function &function : llvm::make_early_inc_range(module)) {
      function.removeDeadConstantUsers();
      if (!function.use_empty() || (!function.isDeclaration() && !IsNumbered(function))) continue;
      function.eraseFromParent();
      again = true;
    }
  }
}

bool CutModule(llvm::Module &module, const ModuleCut &cut, std::vector<std::string> &locals, std::string &missing)
{
  for (const char *list : {"llvm.global_ctors", "llvm.global_dtors", "llvm.used", "llvm.compiler.used"}) {
    if (llvm::GlobalVariable *variable = module.getGlobalVariable(list)) variable->eraseFromParent();
  }
  module.setModuleInlineAsm("");
  std::unordered_set<std::string_view> constructors(cut.constructors.begin(), cut.constructors.end());
  UZ found = 0;
  auto wanted = [&](const llvm::GlobalValue &value) {
    std::string name = value.getName().str();
    return cut.keep.contains(name) || constructors.contains(name) ||
           (name.starts_with("_ZGV") && cut.keep.contains(GuardedVariable(name))); // a variable's guard goes with it
  };
  auto count = [&](const llvm::GlobalValue &value) {
    std::string name = value.getName().str();
    found += cut.keep.contains(name) || constructors.contains(name);
  };

  for (llvm::GlobalAlias &alias : llvm::make_early_inc_range(module.aliases())) {
    llvm::GlobalObject *target = alias.getAliaseeObject();
    if (wanted(alias) && target && wanted(*target)) {
      alias.setLinkage(llvm::GlobalValue::ExternalLinkage);
      count(alias);
      continue;
    }
    std::string name = alias.getName().str();
    bool local = alias.hasLocalLinkage();
    alias.setName("");
    llvm::GlobalValue *stand_in = nullptr;
    if (auto *type = llvm::dyn_cast<llvm::FunctionType>(alias.getValueType())) {
      stand_in = llvm::Function::Create(type, llvm::GlobalValue::ExternalLinkage, name, &module);
    } else {
      stand_in = new llvm::GlobalVariable(module, alias.getValueType(), false, llvm::GlobalValue::ExternalLinkage, nullptr, name);
    }
    if (local) locals.push_back(name);
    alias.replaceAllUsesWith(stand_in);
    alias.eraseFromParent();
  }
  for (llvm::Function &function : module) {
    if (function.isDeclaration()) continue;
    function.setComdat(nullptr);
    if (wanted(function)) {
      count(function);
      // Nothing refers to a constructor, so as a local one it would be dropped.
      if (!function.hasLocalLinkage() || constructors.contains(std::string_view(function.getName()))) function.setLinkage(llvm::GlobalValue::ExternalLinkage);
      continue;
    }
    if (IsNumbered(function)) continue; // goes if nothing wanted uses it
    if (function.hasFnAttribute(llvm::Attribute::AlwaysInline)) { // the program needn't have one to call
      if (!function.hasLocalLinkage()) function.setLinkage(llvm::GlobalValue::AvailableExternallyLinkage);
      continue;
    }
    if (function.hasLocalLinkage()) locals.push_back(function.getName().str());
    function.deleteBody(); // which makes it external
    function.setSubprogram(nullptr);
  }
  for (llvm::GlobalVariable &variable : module.globals()) {
    if (variable.isDeclaration()) continue;
    variable.setComdat(nullptr);
    if (wanted(variable)) {
      count(variable);
      if (!variable.hasLocalLinkage()) variable.setLinkage(llvm::GlobalValue::ExternalLinkage);
      continue;
    }
    if (IsNumbered(variable) || variable.getName().starts_with("llvm.")) continue;
    if (variable.hasLocalLinkage()) locals.push_back(variable.getName().str());
    variable.setInitializer(nullptr);
    variable.setLinkage(llvm::GlobalValue::ExternalLinkage);
  }
  // Numbered functions that only init functions left out use would be kept by those.
  for (bool again = true; again;) {
    again = false;
    for (llvm::Function &function : llvm::make_early_inc_range(module)) {
      if (function.isDeclaration() || !IsNumbered(function) || wanted(function)) continue;
      function.removeDeadConstantUsers();
      if (!function.use_empty()) continue;
      function.eraseFromParent();
      again = true;
    }
  }
  DropUnused(module);
  if (found == cut.keep.size() + constructors.size()) return true;
  for (const std::string &name : cut.keep) {
    const llvm::GlobalValue *value = module.getNamedValue(name);
    if (!value || value->isDeclaration()) missing = name;
  }
  if (missing.empty()) missing = "a constructor";
  return false;
}
