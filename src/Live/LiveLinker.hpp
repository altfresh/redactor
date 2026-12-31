#pragma once

#include "LiveProtocol.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The symbols of a program on disk, and of what was patched into it since it
// started. Static ones are kept apart by the object file they came from.
struct ProgramImage
{
  struct Symbol
  {
    U64 value = 0; // as in the file; relative to exe_base
    U64 size = 0;
    U8 type = 0;   // STT_*
  };
  using Table = std::unordered_map<std::string, Symbol>;
  struct Unit
  {
    std::string file; // the source's base name, all ELF keeps of it
    Table symbols;
  };

  std::string path;
  Table globals;
  std::vector<Unit> units;
  // Every static symbol again, by name alone, for the linkers (mold) that make shared
  // definitions of inline things static in a program. An empty size and type 255: ambiguous.
  Table demoted;
  U64 tls_size = 0; // rounded up to its alignment
  bool position_independent = false;
  U64 exe_base = 0; // where it is loaded, once it runs

  bool Load(const std::string &path, std::string &error);
  // Which of `units` an object file became; -1 if none fits.
  // `only_one`: no other source of the build has that file name. `differences`: symbols that one has and the other doesn't.
  int FindUnit(const std::string &source, const std::string &object_path, bool only_one, UZ &differences) const;
  // `shared`: the name means the same in every unit, so it isn't only this one's.
  const Symbol *Find(std::string_view name, int unit, bool shared) const;
};

// What patches added or replaced, at final addresses.
struct PatchedSymbols
{
  std::unordered_map<std::string, U64> globals;
  std::unordered_map<std::string, U64> locals; // "unit:name"
  // Where the versions of a function are, by the address it's known by: a new one takes over all of them.
  std::unordered_map<U64, std::vector<U64>> versions;
  void Add(const PatchedSymbols &more);
};

struct LinkObject
{
  const std::string *object = nullptr;
  int unit = -1;
  const std::vector<std::string> *functions = nullptr;    // what it replaces (PatchResult::functions)
  const std::vector<std::string> *constructors = nullptr; // to run
};

struct LinkInput
{
  LinkObject object;
  const ProgramImage *image = nullptr;
  const PatchedSymbols *patched = nullptr;
  U64 arena = 0; // the free part of it
  U64 arena_end = 0;
  // Addresses of symbols in shared libraries, 0 for each one there is none of.
  std::function<std::vector<U64>(const std::vector<std::string> &names)> resolve;
};

struct LinkOutput
{
  bool ok = false;
  std::string error;
  std::string message; // the body of a LIVE_MSG_APPLY
  U64 arena = 0;       // the free part of it after this
  int replaced = 0;    // functions that were in the program
  int added = 0;       // functions that weren't
  int coroutines = 0;  // replaced ones that are coroutines
  std::vector<std::pair<U64, U64>> old_code; // address and size of what was replaced, where known
  PatchedSymbols changes; // to add to `patched` once applied
};

LinkOutput LinkPatch(const LinkInput &input);
