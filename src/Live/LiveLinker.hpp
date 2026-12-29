#pragma once

#include "LiveCompare.hpp"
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
  struct Segment { U64 address, offset, file_size, size; };
  struct Relocation { U64 offset; U64 addend; bool known; }; // known: base + addend

  std::string path;
  Table globals;
  std::vector<Unit> units;
  // Every static symbol again, by name alone, for the linkers (mold) that make shared
  // definitions of inline things static in a program. An empty size and type 255: ambiguous.
  Table demoted;
  std::vector<Segment> segments;
  std::vector<Relocation> relocations; // what the loader changes, sorted
  U64 tls_size = 0; // rounded up to its alignment
  bool position_independent = false;
  bool packed_relocations = false; // which aren't read
  U64 exe_base = 0; // where it is loaded, once it runs

  bool Load(const std::string &path, std::string &error);
  // Which of `units` an object file became; -1 if none fits.
  // `only_one`: no other source of the build has that file name. `differences`: symbols that one has and the other doesn't.
  int FindUnit(const std::string &source, const std::string &object_path, bool only_one, UZ &differences) const;
  // `shared`: the name means the same in every unit, so it isn't only this one's.
  const Symbol *Find(std::string_view name, int unit, bool shared) const;
  // What is at an address when the program starts, before any of its code runs. False if that can't be told.
  bool FirstBytes(U64 address, U64 size, std::string &out) const;
};

// What an object file has for others and wants from them.
struct ObjectSymbols
{
  std::unordered_set<std::string> shared; // weak definitions
  std::unordered_set<std::string> strong;
  std::unordered_set<std::string> wanted;
};
// Adds to `out`.
bool ReadObjectSymbols(std::string_view object, ObjectSymbols &out);

// What patches added or replaced, at final addresses.
struct PatchedSymbols
{
  std::unordered_map<std::string, U64> globals;
  std::unordered_map<std::string, U64> locals; // "unit:name"
  // Where the versions of a function are, by the address it's known by: a new one takes over all of them.
  std::unordered_map<U64, std::vector<U64>> versions;
  std::unordered_map<U64, std::string> first_bytes; // of variables, by address
  void Add(const PatchedSymbols &more);
};

struct LinkObject
{
  const std::string *object = nullptr;
  int unit = -1;
  // Of a patch of function bodies: what it replaces (PatchResult::functions).
  const std::vector<std::string> *functions = nullptr;
  // Of a whole comparison: what each symbol is for. Those not in it are the object's own business.
  const std::unordered_map<std::string, SymbolAction> *symbols = nullptr;
  const std::vector<std::string> *locals = nullptr;       // names it refers to that are the unit's own
  const std::vector<std::string> *constructors = nullptr; // to run
};

struct LinkInput
{
  std::vector<LinkObject> objects;
  const ProgramImage *image = nullptr;
  const PatchedSymbols *patched = nullptr;
  // Whether what the program has under a name isn't what the source says any more.
  std::function<bool(std::string_view name, int unit)> outdated;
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
  std::vector<std::string> untouched;        // variables that must still have their first value
  PatchedSymbols changes; // to add to `patched` once applied
};

LinkOutput LinkPatch(const LinkInput &input);
