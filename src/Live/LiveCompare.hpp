#pragma once

#include "Basics/Types.hpp"

#include <string>
#include <string_view>
#include <vector>

// What functions have in them that outlives a call: static variables, types and lambdas. Compared
// between two versions of the functions, it says whether the new code can go on with what the old
// code made. No clang here.

struct VariableInfo // a static one in a function
{
  std::string name;
  std::string spelled;  // as in the source
  U64 type = 0;
  U64 dynamic_init = 0; // of what computes its first value; 0: nothing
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

struct LambdaInfo
{
  std::string context; // the function it's in, or the variable
  U64 shape = 0;       // its captures and its signature
  U64 body = 0;
  std::string id;      // how its name is numbered: "$3" or "U2" (see LiveCompiler); empty: not known
};

struct UnitSummary
{
  std::vector<LambdaInfo> lambdas;
  std::vector<VariableInfo> statics;
  std::vector<RecordInfo> records;
};

// Empty if what exists can be used by the new code, or else why not.
std::string CompareRecords(const std::vector<RecordInfo> &before, const std::vector<RecordInfo> &after);
std::string CompareStatics(const std::vector<VariableInfo> &before, const std::vector<VariableInfo> &after);

// Which running lambda each new one is: the ids to give to `after`, one per lambda. One that is
// nothing's successor gets a new id, so closures made before keep the code they were made with.
struct LambdaMatch
{
  std::vector<std::string> ids;
  int left_behind = 0;  // running lambdas with no successor of the same shape
};
LambdaMatch MatchLambdas(const std::vector<LambdaInfo> &before, const std::vector<LambdaInfo> &after, U64 &next_id);
