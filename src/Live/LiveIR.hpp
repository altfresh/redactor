#pragma once

#include "LiveCompare.hpp"

namespace llvm { class Module; }

// Reads and trims a compiled module (LLVM's representation of it, before any
// machine code). Two versions of a unit have the same hash for a function if and only if
// they'd get the same instructions for it, whatever lines it is on and whatever number
// clang gave to its string constants.

// Fills in `functions`, `variables`, `referenced` and `startup`. The variables lack what only the
// source says (type, spelled, in_function). `init_lines`, per init function, are the file and line of its variable.
struct InitFunction
{
  std::string name;
  std::string file;
  U32 line = 0;
  U64 hash = 0; // the same wherever its variable is moved to
};
void SummarizeModule(llvm::Module &module, UnitSummary &out, std::vector<InitFunction> &init_functions);

// What a patch is made of.
struct ModuleCut
{
  std::unordered_set<std::string> keep;      // functions and variables to define
  std::vector<std::string> constructors;     // init functions to keep
};
// Leaves only that in the module, everything else as references to the running program.
// `locals` gets the referenced names that are the unit's own. False: something to keep isn't there.
bool CutModule(llvm::Module &module, const ModuleCut &cut, std::vector<std::string> &locals, std::string &missing);

// Unused constants, and declarations nothing refers to: they would still be compiled or looked up.
void DropUnused(llvm::Module &module);
