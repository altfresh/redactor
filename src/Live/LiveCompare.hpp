#pragma once

#include "Basics/Types.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// What a translation unit compiles to, boiled down so that two versions of it can
// be compared, and what it takes to turn the one that runs into the other. No clang here.

enum class LiveLinkage : U8
{
  LOCAL,  // static, or in an unnamed namespace
  SHARED, // inline or a template: many units may have it, the program has one
  STRONG,
};

struct FunctionInfo
{
  std::string name;
  LiveLinkage linkage = LiveLinkage::STRONG;
  U64 type = 0;  // its parameters and result, as the machine sees them
  U64 hash = 0;  // everything it does
  U64 loose = 0; // the same but for line numbers (__LINE__); only for main
  std::string alias_of;
};

struct VariableInfo
{
  std::string name;
  std::string spelled; // as in the source
  LiveLinkage linkage = LiveLinkage::STRONG;
  U64 type = 0;        // its C++ type
  U64 size = 0;
  U64 init = 0;        // of the value it has before any code runs
  U64 dynamic_init = 0; // of what computes its value when the program starts or gets to it; 0: nothing
  std::string init_function; // which does that, for one that isn't in a function
  bool constant = false;
  bool is_thread_local = false;
  bool in_function = false;
  bool never_used = false; // but for its constructor, whose effects it must be there for
};

struct FieldInfo
{
  std::string name;
  std::string type;
  U64 offset = 0; // in bits
};

struct RecordInfo
{
  std::string name;    // with all it is in; what comes after a \x1f only tells it from others, and isn't for showing
  U64 layout = 0; // size, alignment, bases and virtual functions
  bool is_dynamic = false;
  std::vector<FieldInfo> fields;
};

struct EnumInfo
{
  std::string name;    // likewise; all the unnamed ones of a scope share one
  std::vector<std::pair<std::string, I64>> values;
};

struct LambdaInfo
{
  std::string context; // the function it's in, or the variable
  U64 shape = 0;       // its captures and its signature
  U64 body = 0;
  std::string id;      // how its name is numbered: "$3" or "U2" (see LiveCompiler); empty: not known
  bool at_namespace_scope = false; // numbered across the unit, not in its function
};

// The variable a guard is for: `_ZGVN1A1bE` for `_ZN1A1bE`, `_ZGV6shared` for `shared`.
std::string GuardedVariable(std::string_view guard);

struct UnitSummary
{
  std::vector<LambdaInfo> lambdas;
  std::vector<VariableInfo> statics; // the ones in functions, from the source
  std::vector<RecordInfo> records;
  std::vector<EnumInfo> enums;
  // From the compiled code:
  std::vector<FunctionInfo> functions;
  std::vector<VariableInfo> variables;
  std::vector<std::string> referenced; // names it takes from elsewhere
  std::vector<std::string> files;      // it includes, and itself
  U64 startup = 0;                     // of what runs at the start that isn't a variable's
};

// What to take from a unit's new version, and what to do with it.
enum class SymbolAction : U8
{
  REPLACE, // calls to the running one go to this one
  FRESH,   // the program has none, or one that must stay as it is for whoever has it
  WRITE,   // the running one's bytes become this one's: a constant
  WRITE_IF_UNTOUCHED, // the same, for a variable that still has its first value
};

struct UnitPlan
{
  std::string refusal; // not empty: only a build will do
  std::unordered_map<std::string, SymbolAction> symbols;
  std::vector<std::string> constructors; // functions to run once, in order
  std::vector<std::string> gone;         // functions and variables other units could use that it doesn't define any more
  std::vector<std::string> notes;        // for the user
  std::vector<std::string> changed;      // the functions, for showing
  bool Nothing() const { return symbols.empty() && constructors.empty(); }
};

struct CompareContext
{
  // Whether the running program has a current version of this from another unit, one that isn't
  // part of this change or has been through it already.
  std::function<bool(std::string_view name)> live_elsewhere;
  // Whether a unit linked before this one, and not part of this change, has it: then that's the one a build uses.
  std::function<bool(std::string_view name)> earlier_elsewhere;
  // Whether another unit of the same change has taken care of it.
  std::function<bool(std::string_view name)> done_already;
  std::function<std::string(std::string_view name)> demangle;
};

// Empty if objects that exist can be used by the new code.
std::string CompareRecords(const std::vector<RecordInfo> &before, const std::vector<RecordInfo> &after);
std::string CompareEnums(const std::vector<EnumInfo> &before, const std::vector<EnumInfo> &after);
std::string CompareStatics(const std::vector<VariableInfo> &before, const std::vector<VariableInfo> &after);

UnitPlan CompareUnits(const UnitSummary &before, const UnitSummary &after, const CompareContext &context);

// Which running lambda each new one is: the ids to give to `after`, one per lambda. One that is
// nothing's successor gets a new id, so closures made before keep the code they were made with.
struct LambdaMatch
{
  std::vector<std::string> ids;
  bool changed = false; // some list isn't what it was, so the numbers clang would give are off
  int left_behind = 0;  // running lambdas with no successor of the same shape
};
LambdaMatch MatchLambdas(const std::vector<LambdaInfo> &before, const std::vector<LambdaInfo> &after, U64 &next_id);
