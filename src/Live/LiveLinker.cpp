#include "LiveLinker.hpp"

#if defined(__linux__) && defined(__x86_64__)

#include "Basics/FS.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <filesystem>
#include <unordered_set>

namespace
{

// A view of an ELF file's sections and symbols, bounds checked.
struct Elf
{
  std::string_view bytes;
  Elf64_Ehdr header = {};
  std::vector<Elf64_Shdr> sections;
  std::vector<Elf64_Sym> symbols;
  std::string_view strings;

  bool Read(std::string_view file)
  {
    bytes = file;
    if (bytes.size() < sizeof header) return false;
    memcpy(&header, bytes.data(), sizeof header);
    if (memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 || header.e_ident[EI_CLASS] != ELFCLASS64 || header.e_machine != EM_X86_64) return false;
    if (header.e_shoff > bytes.size() || (UZ)header.e_shnum * sizeof(Elf64_Shdr) > bytes.size() - header.e_shoff) return false;
    sections.resize(header.e_shnum);
    if (!sections.empty()) memcpy(sections.data(), bytes.data() + header.e_shoff, sections.size() * sizeof(Elf64_Shdr));
    for (const Elf64_Shdr &section : sections) {
      if (section.sh_type != SHT_SYMTAB || section.sh_link >= sections.size()) continue;
      std::string_view table = Contents(section);
      symbols.resize(table.size() / sizeof(Elf64_Sym));
      if (!symbols.empty()) memcpy(symbols.data(), table.data(), symbols.size() * sizeof(Elf64_Sym));
      strings = Contents(sections[section.sh_link]);
    }
    return true;
  }

  std::string_view Contents(const Elf64_Shdr &section) const
  {
    if (section.sh_type == SHT_NOBITS || section.sh_offset > bytes.size() || section.sh_size > bytes.size() - section.sh_offset) return {};
    return bytes.substr(section.sh_offset, section.sh_size);
  }

  std::string_view Name(const Elf64_Sym &symbol) const
  {
    if (symbol.st_name >= strings.size()) return {};
    return strings.data() + symbol.st_name; // the table ends with a NUL
  }

  std::string_view Name(const Elf64_Shdr &section) const
  {
    if (header.e_shstrndx >= sections.size()) return {};
    std::string_view names = Contents(sections[header.e_shstrndx]);
    return section.sh_name < names.size() ? std::string_view(names.data() + section.sh_name) : std::string_view();
  }
};

bool ReadFile(const std::string &path, std::string &out)
{
  auto bytes = FS::Local::ReadRawFileString(path);
  if (!bytes) return false;
  out = std::move(*bytes);
  return true;
}

U64 AlignTo(U64 value, U64 alignment)
{
  return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
}

// Functions clang makes up and numbers within the unit (`__cxx_global_array_dtor.3`): the
// program's one of the same name is for something else.
bool IsNumbered(std::string_view name) { return name == "__tls_init" || name.starts_with("GCC_except_table") || name.starts_with("__cxx_global_") || name.starts_with("_GLOBAL__sub_") || name.starts_with("_GLOBAL__I_"); }

// What clang splits off a coroutine. A suspended one keeps its frame, laid out by the version
// that made it, so it has to go on in that version's parts.
bool IsCoroutinePart(std::string_view name) { return name.ends_with(".resume") || name.ends_with(".destroy") || name.ends_with(".cleanup"); }

} // namespace

bool ProgramImage::Load(const std::string &file_path, std::string &error)
{
  std::string file;
  Elf elf;
  if (!ReadFile(file_path, file) || !elf.Read(file)) {
    error = "can't read the program " + file_path;
    return false;
  }
  if (elf.symbols.empty()) {
    error = file_path + " has no symbol table (it's stripped)";
    return false;
  }
  path = file_path;
  globals.clear();
  demoted.clear();
  units.clear();
  packed_relocations = false;
  segments.clear();
  relocations.clear();
  position_independent = elf.header.e_type == ET_DYN;
  for (UZ i = 0; i < elf.header.e_phnum; i++) {
    Elf64_Phdr ph;
    UZ at = elf.header.e_phoff + i * sizeof ph;
    if (at + sizeof ph > file.size()) break;
    memcpy(&ph, file.data() + at, sizeof ph);
    if (ph.p_type == PT_TLS) tls_size = AlignTo(ph.p_memsz, ph.p_align);
    if (ph.p_type == PT_LOAD) segments.push_back({ph.p_vaddr, ph.p_offset, ph.p_filesz, ph.p_memsz});
  }
  for (const Elf64_Shdr &section : elf.sections) {
    if (!(section.sh_flags & SHF_ALLOC)) continue;
    std::string_view table = elf.Contents(section);
    if (section.sh_type == SHT_RELR) { packed_relocations = true; continue; }
    if (section.sh_type != SHT_RELA) continue;
    for (UZ at = 0; at + sizeof(Elf64_Rela) <= table.size(); at += sizeof(Elf64_Rela)) {
      Elf64_Rela rela;
      memcpy(&rela, table.data() + at, sizeof rela);
      relocations.push_back({rela.r_offset, (U64)rela.r_addend, ELF64_R_TYPE(rela.r_info) == R_X86_64_RELATIVE});
    }
  }
  std::sort(relocations.begin(), relocations.end(), [](const Relocation &a, const Relocation &b) { return a.offset < b.offset; });
  for (const Elf64_Sym &symbol : elf.symbols) {
    U8 type = ELF64_ST_TYPE(symbol.st_info);
    if (type == STT_FILE) {
      units.push_back({std::string(elf.Name(symbol)), {}});
      continue;
    }
    if (symbol.st_shndx == SHN_UNDEF || type == STT_SECTION || symbol.st_name == 0) continue;
    Symbol entry = {symbol.st_value, symbol.st_size, type};
    if (ELF64_ST_BIND(symbol.st_info) == STB_LOCAL) {
      std::string name(elf.Name(symbol));
      if (!units.empty()) units.back().symbols.emplace(name, entry);
      auto [known, fresh] = demoted.emplace(std::move(name), entry);
      if (!fresh && known->second.value != entry.value) known->second.type = 255;
    } else {
      globals.insert_or_assign(std::string(elf.Name(symbol)), entry);
    }
  }
  return true;
}

int ProgramImage::FindUnit(const std::string &source, const std::string &object_path, bool only_one, UZ &differences) const
{
  differences = 0;
  std::string base = std::filesystem::path(source).filename().string();
  std::vector<int> candidates;
  for (UZ i = 0; i < units.size(); i++) {
    if (units[i].file == base) candidates.push_back((int)i);
  }
  if (candidates.empty()) return -1;
  if (candidates.size() == 1 && only_one) return candidates[0];

  // Sources in different directories can share a name; their symbols tell them apart. Only the static ones are
  // sure to be in the program under this file; but a linker (mold) may put all the others there too.
  std::string file;
  Elf elf;
  if (!ReadFile(object_path, file) || !elf.Read(file)) return -1;
  std::vector<std::string> names;
  std::unordered_set<std::string_view> all;
  for (const Elf64_Sym &symbol : elf.symbols) {
    U8 type = ELF64_ST_TYPE(symbol.st_info);
    if (type == STT_FILE || type == STT_SECTION || symbol.st_name == 0) continue;
    all.insert(elf.Name(symbol));
    if (ELF64_ST_BIND(symbol.st_info) != STB_LOCAL) continue;
    names.push_back(std::string(elf.Name(symbol)));
  }
  int best = -1;
  bool tied = false;
  for (int candidate : candidates) {
    const Table &symbols = units[(UZ)candidate].symbols;
    UZ differs = 0;
    for (const std::string &name : names) differs += !symbols.contains(name);
    for (const auto &[name, symbol] : symbols) differs += !all.contains(name);
    if (best >= 0 && differs == differences) tied = true;
    if (best < 0 || differs < differences) { best = candidate; differences = differs; tied = false; }
  }
  return tied ? -1 : best;
}

const ProgramImage::Symbol *ProgramImage::Find(std::string_view name, int unit, bool shared) const
{
  std::string key(name);
  if (unit >= 0 && (UZ)unit < units.size()) {
    if (auto found = units[(UZ)unit].symbols.find(key); found != units[(UZ)unit].symbols.end()) return &found->second;
  }
  if (auto found = globals.find(key); found != globals.end()) return &found->second;
  if (!shared) return nullptr;
  auto found = demoted.find(key);
  return found == demoted.end() || found->second.type == 255 ? nullptr : &found->second;
}

bool ProgramImage::FirstBytes(U64 address, U64 size, std::string &out) const
{
  if (packed_relocations) return false;
  for (const Segment &segment : segments) {
    if (address < segment.address || address + size > segment.address + segment.size) continue;
    out.assign(size, '\0');
    U64 in = address - segment.address;
    if (in < segment.file_size) {
      FILE *file = fopen(path.c_str(), "rb");
      if (!file) return false;
      U64 want = std::min(size, segment.file_size - in);
      bool got = fseek(file, (long)(segment.offset + in), SEEK_SET) == 0 && fread(out.data(), 1, want, file) == want;
      fclose(file);
      if (!got) return false;
    }
    auto at = std::lower_bound(relocations.begin(), relocations.end(), address >= 7 ? address - 7 : 0,
                               [](const Relocation &relocation, U64 from) { return relocation.offset < from; });
    for (; at != relocations.end() && at->offset < address + size; ++at) {
      if (!at->known || at->offset < address || at->offset + 8 > address + size) return false;
      U64 value = exe_base + at->addend;
      memcpy(out.data() + (at->offset - address), &value, 8);
    }
    return true;
  }
  return false;
}

bool ReadObjectSymbols(std::string_view object, ObjectSymbols &out)
{
  Elf elf;
  if (!elf.Read(object)) return false;
  for (const Elf64_Sym &symbol : elf.symbols) {
    U8 bind = ELF64_ST_BIND(symbol.st_info);
    if (bind == STB_LOCAL || symbol.st_name == 0) continue;
    std::string name(elf.Name(symbol));
    if (symbol.st_shndx == SHN_UNDEF) out.wanted.insert(std::move(name));
    else if (bind == STB_WEAK) out.shared.insert(std::move(name));
    else out.strong.insert(std::move(name));
  }
  return true;
}

void PatchedSymbols::Add(const PatchedSymbols &more)
{
  for (const auto &[name, address] : more.globals) globals[name] = address;
  for (const auto &[name, address] : more.locals) locals[name] = address;
  for (const auto &[address, list] : more.versions) {
    std::vector<U64> &all = versions[address];
    all.insert(all.end(), list.begin(), list.end());
  }
  for (const auto &[address, bytes] : more.first_bytes) first_bytes[address] = bytes;
}

LinkOutput LinkPatch(const LinkInput &input)
{
  LinkOutput output;
  auto fail = [&](std::string why) {
    output.ok = false;
    output.error = std::move(why);
    return output;
  };
  U64 base = input.image->position_independent ? input.image->exe_base : 0;

  // ---- Where each section goes: code, constants and variables, on pages of their own.
  struct Group { std::string bytes; U64 address = 0; LiveProt prot; };
  Group groups[3] = {{{}, 0, LIVE_PROT_EXEC}, {{}, 0, LIVE_PROT_READ}, {{}, 0, LIVE_PROT_WRITE}};
  struct Place { int group = -1; U64 offset = 0; };
  // `address` is what it's known by, `code` what calls from this patch may as well go to.
  struct Target { U64 address = 0; U64 code = 0; bool known = false; bool tls = false; };
  struct Part
  {
    Elf elf;
    std::vector<Place> places;
    std::vector<Target> targets;
    U64 stubs_offset = 0, slots_offset = 0;
    UZ eh_frame = 0;
    bool has_initializers = false;
  };
  std::vector<Part> parts(input.objects.size());
  for (UZ p = 0; p < parts.size(); p++) {
    Part &part = parts[p];
    Elf &elf = part.elf;
    if (!elf.Read(*input.objects[p].object)) return fail("the compiler's object file is malformed");
    part.places.resize(elf.sections.size());
    part.targets.resize(elf.symbols.size());
    for (UZ i = 0; i < elf.sections.size(); i++) {
      const Elf64_Shdr &section = elf.sections[i];
      if (!(section.sh_flags & SHF_ALLOC) || section.sh_size == 0) continue;
      if (section.sh_flags & SHF_TLS) return fail("a thread_local variable was added");
      std::string_view name = elf.Name(section);
      if (section.sh_type == SHT_INIT_ARRAY || name.starts_with(".ctors") || name.starts_with(".init_array")) {
        part.has_initializers = true;
        continue;
      }
      int group = section.sh_flags & SHF_EXECINSTR ? 0 : section.sh_flags & SHF_WRITE ? 2 : 1;
      std::string &bytes = groups[group].bytes;
      bytes.resize(AlignTo(bytes.size(), std::max<U64>(section.sh_addralign, 1)));
      part.places[i] = {group, bytes.size()};
      if (section.sh_type == SHT_NOBITS) {
        bytes.resize(bytes.size() + section.sh_size);
      } else {
        std::string_view contents = elf.Contents(section);
        if (contents.size() != section.sh_size) return fail("the compiler's object file is malformed");
        bytes.append(contents);
      }
      if (name == ".eh_frame") {
        part.eh_frame = i;
        bytes.append(4, '\0'); // its end
      }
    }
    // Slots for addresses out of reach, and jumps through them. There can't be more
    // than one of each per symbol.
    groups[0].bytes.resize(AlignTo(groups[0].bytes.size(), 16));
    part.stubs_offset = groups[0].bytes.size();
    groups[0].bytes.resize(part.stubs_offset + elf.symbols.size() * 8, '\xcc');
    groups[1].bytes.resize(AlignTo(groups[1].bytes.size(), 8));
    part.slots_offset = groups[1].bytes.size();
    groups[1].bytes.resize(part.slots_offset + elf.symbols.size() * 2 * 8);
  }

  U64 cursor = AlignTo(input.arena, 4096);
  for (Group &group : groups) {
    group.address = cursor;
    cursor += AlignTo(group.bytes.size(), 4096);
  }
  if (cursor > input.arena_end) return fail("no room left for patches; a restart frees it");
  output.arena = cursor;
  auto section_address = [&](const Part &part, UZ index) {
    return index < part.places.size() && part.places[index].group >= 0 ? groups[part.places[index].group].address + part.places[index].offset : 0;
  };

  // ---- What each symbol is: first the ones the patch defines, then those it refers to.
  std::vector<LiveRedirect> redirects;
  std::vector<std::pair<LiveWrite, std::string>> writes; // and what is expected there
  std::unordered_map<std::string, U64> new_code; // functions replaced here, by the name others use

  // What the program has under a name now.
  auto existing = [&](std::string_view name, int unit, bool shared, Target &out, U64 *size = nullptr) {
    std::string key(name);
    if (auto found = input.patched->locals.find(std::to_string(unit) + ":" + key); found != input.patched->locals.end()) {
      out = {found->second, found->second, true, false};
      return true;
    }
    if (shared) {
      if (auto found = input.patched->globals.find(key); found != input.patched->globals.end()) {
        out = {found->second, found->second, true, false};
        return true;
      }
    }
    if (const ProgramImage::Symbol *symbol = input.image->Find(name, unit, shared)) {
      if (size) *size = symbol->size;
      if (symbol->type == STT_TLS) out = {symbol->value - input.image->tls_size, 0, true, true};
      else if (symbol->type == STT_GNU_IFUNC) return false;
      else out = {base + symbol->value, base + symbol->value, true, false};
      return true;
    }
    return false;
  };

  for (UZ p = 0; p < parts.size(); p++) {
    Part &part = parts[p];
    const LinkObject &object = input.objects[p];
    const Elf &elf = part.elf;
    std::unordered_set<std::string_view> replaced;
    if (object.functions) replaced.insert(object.functions->begin(), object.functions->end());
    UZ placed = 0;
    std::string added_variable;

    for (UZ i = 1; i < elf.symbols.size(); i++) {
      const Elf64_Sym &symbol = elf.symbols[i];
      U8 type = ELF64_ST_TYPE(symbol.st_info);
      std::string_view name = elf.Name(symbol);
      if (type == STT_FILE || symbol.st_shndx == SHN_UNDEF) continue;
      if (symbol.st_shndx == SHN_ABS) { part.targets[i] = {symbol.st_value, symbol.st_value, true, false}; continue; }
      if (symbol.st_shndx == SHN_COMMON || symbol.st_shndx >= part.places.size()) return fail("a common symbol was added");
      U64 address = section_address(part, symbol.st_shndx) + (type == STT_SECTION ? 0 : symbol.st_value);
      part.targets[i] = {address, address, true, false};
      int group = part.places[symbol.st_shndx].group;
      if (type == STT_SECTION || name.empty() || name.starts_with(".L") || group < 0 || IsNumbered(name)) continue;
      if (name.starts_with("_ZTW") || name.starts_with("_ZTH")) { // for a thread_local variable; never replaced
        if (Target old_one; !existing(name, object.unit, true, old_one)) output.changes.globals[std::string(name)] = address;
        continue;
      }
      if (IsCoroutinePart(name)) {
        if (Target old_part; name.ends_with(".resume") && existing(name, object.unit, false, old_part)) output.coroutines++;
        output.changes.locals[std::to_string(object.unit) + ":" + std::string(name)] = address; // nothing refers to it but its own object
        continue;
      }

      bool local = ELF64_ST_BIND(symbol.st_info) == STB_LOCAL;
      auto add = [&] {
        if (local) output.changes.locals[std::to_string(object.unit) + ":" + std::string(name)] = address;
        else output.changes.globals[std::string(name)] = address;
        if (group != 2) return;
        // For telling later whether it still has this value.
        output.changes.first_bytes[address] = std::string(symbol.st_size, '\0');
      };
      auto replace = [&](const Target &old, U64 size) {
        part.targets[i] = {old.address, address, true, false}; // pointers to it stay the ones it has always had
        new_code[(local ? std::to_string(object.unit) + ":" : ":") + std::string(name)] = address;
        redirects.push_back({old.address, address});
        output.old_code.push_back({old.address, size});
        if (auto versions = input.patched->versions.find(old.address); versions != input.patched->versions.end()) {
          for (U64 version : versions->second) redirects.push_back({version, address});
        }
        output.changes.versions[old.address].push_back(address);
        output.replaced++;
      };

      Target old;
      U64 old_size = 0;
      if (object.symbols) {
        bool guard = name.starts_with("_ZGV"); // goes with its variable
        auto action = object.symbols->find(guard ? GuardedVariable(name) : std::string(name));
        if (action == object.symbols->end()) continue;
        if (!guard) placed++;
        bool had = existing(name, object.unit, !local, old, &old_size) && !old.tls;
        if (guard || action->second == SymbolAction::FRESH || !had) {
          if (!had && (action->second == SymbolAction::WRITE || action->second == SymbolAction::WRITE_IF_UNTOUCHED) && !guard) {
            return fail("the program doesn't have `" + std::string(name) + "`");
          }
          add();
          output.added += group == 0;
        } else if (action->second == SymbolAction::REPLACE) {
          replace(old, old_size);
        } else {
          LiveWrite write = {old.address, address, symbol.st_size, 0};
          std::string expected;
          if (old_size && old_size != symbol.st_size) return fail("the size of `" + std::string(name) + "` changed");
          if (action->second == SymbolAction::WRITE_IF_UNTOUCHED) {
            auto first = input.patched->first_bytes.find(old.address);
            bool known = first != input.patched->first_bytes.end();
            if (known) expected = first->second;
            if ((!known && !input.image->FirstBytes(old.address - base, symbol.st_size, expected)) || expected.size() != symbol.st_size) {
              return fail("the first value of `" + std::string(name) + "` changed, and whether the program has used it since can't be told");
            }
            write.expected = expected.size();
            output.untouched.push_back(std::string(name));
          }
          part.targets[i] = {old.address, old.address, true, false};
          output.changes.first_bytes[old.address] = std::string(symbol.st_size, '\0');
          writes.push_back({write, std::move(expected)});
        }
        continue;
      }

      // A patch of function bodies.
      bool is_function = group == 0;
      bool outdated = input.outdated && input.outdated(name, object.unit);
      if (!outdated && existing(name, object.unit, !local, old, &old_size) && !old.tls) {
        part.targets[i] = old;
        if (is_function && (replaced.contains(name) || local)) replace(old, old_size);
        continue;
      }
      if (name.starts_with("_ZGV")) { // the guard of a static variable
        Target variable;
        bool had_variable = existing(GuardedVariable(name), object.unit, !local, variable);
        if (had_variable && name.starts_with("_ZGVZ")) return fail("a static variable that's already initialized is now initialized another way");
        if (had_variable) continue;
      }
      if (is_function) output.added += replaced.contains(name) ? 1 : 0;
      else if (group == 2 && !name.starts_with("DW.ref.")) added_variable = std::string(name); // DW.ref: the exception tables'
      add();
    }
    if (object.symbols && placed != object.symbols->size()) return fail("the live compiler left out something that changed");
    if (!object.symbols && part.has_initializers && !added_variable.empty()) {
      return fail("the variable `" + added_variable + "` was added, and may need its constructor run");
    }
  }

  std::vector<std::string> unknown;
  std::vector<std::pair<UZ, UZ>> unknown_at; // part, symbol
  for (UZ p = 0; p < parts.size(); p++) {
    Part &part = parts[p];
    const LinkObject &object = input.objects[p];
    std::unordered_set<std::string_view> locals;
    if (object.locals) locals.insert(object.locals->begin(), object.locals->end());
    for (UZ i = 1; i < part.elf.symbols.size(); i++) {
      const Elf64_Sym &symbol = part.elf.symbols[i];
      if (symbol.st_shndx != SHN_UNDEF || ELF64_ST_TYPE(symbol.st_info) == STT_FILE) continue;
      std::string_view name = part.elf.Name(symbol);
      Target &target = part.targets[i];
      // An undefined name can be a static one whose definition was left out; those
      // (_ZL.., unnamed namespaces) are this unit's or nothing's.
      bool is_static = object.symbols ? locals.contains(name) : name.starts_with("_ZL") || name.starts_with("_ZZL") || name.find("_GLOBAL__N_") != std::string_view::npos;
      if (!is_static) { // one that another part of this patch adds
        if (auto added = output.changes.globals.find(std::string(name)); added != output.changes.globals.end()) {
          target = {added->second, added->second, true, false};
          continue;
        }
      }
      bool found = existing(name, object.unit, !is_static, target);
      // A complete constructor or destructor that was never emitted: the base one is the same
      // (ProgramSymbols has checked, and clang does it too).
      for (UZ at = 1; !found && at + 2 < name.size(); at++) {
        if ((name[at - 1] == 'C' || name[at - 1] == 'D') && name[at] == '1' && (name[at + 1] == 'E' || name[at + 1] == 'I')) {
          std::string base_variant(name);
          base_variant[at] = '2';
          found = existing(base_variant, object.unit, !is_static, target);
        }
      }
      if (found) {
        auto code = new_code.find((is_static ? std::to_string(object.unit) + ":" : ":") + std::string(name));
        if (code != new_code.end()) target.code = code->second;
        continue;
      }
      if (is_static) return fail("the program doesn't have `" + std::string(name) + "`");
      unknown.push_back(std::string(name));
      unknown_at.push_back({p, i});
    }
  }
  if (!unknown.empty()) {
    std::vector<U64> found = input.resolve(unknown);
    for (UZ i = 0; i < unknown.size(); i++) {
      auto [p, index] = unknown_at[i];
      U64 address = i < found.size() ? found[i] : 0;
      bool weak = ELF64_ST_BIND(parts[p].elf.symbols[index].st_info) == STB_WEAK;
      if (!address && !weak && unknown[i] != "_GLOBAL_OFFSET_TABLE_") return fail("nothing in the program defines `" + unknown[i] + "`");
      parts[p].targets[index] = {address, address, true, false};
    }
  }

  // ---- Relocations.
  for (Part &part : parts) {
    const Elf &elf = part.elf;
    std::vector<U64> slots(elf.symbols.size(), 0), tls_slots(elf.symbols.size(), 0), stubs(elf.symbols.size(), 0);
    auto slot_for = [&](UZ symbol, bool tls) {
      U64 &slot = (tls ? tls_slots : slots)[symbol];
      if (!slot) {
        U64 offset = part.slots_offset + (symbol * 2 + tls) * 8;
        memcpy(groups[1].bytes.data() + offset, &part.targets[symbol].address, 8);
        slot = groups[1].address + offset;
      }
      return slot;
    };
    auto stub_for = [&](UZ symbol) {
      U64 &stub = stubs[symbol];
      if (!stub) {
        U64 offset = part.stubs_offset + symbol * 8;
        stub = groups[0].address + offset;
        I32 rel = (I32)(slot_for(symbol, false) - (stub + 6)); // jmp *slot(%rip)
        groups[0].bytes[offset] = '\xff';
        groups[0].bytes[offset + 1] = '\x25';
        memcpy(groups[0].bytes.data() + offset + 2, &rel, 4);
      }
      return stub;
    };

    for (const Elf64_Shdr &section : elf.sections) {
      if (section.sh_type != SHT_RELA || section.sh_info >= part.places.size() || part.places[section.sh_info].group < 0) continue;
      const Place &place = part.places[section.sh_info];
      Group &group = groups[place.group];
      std::string_view table = elf.Contents(section);
      for (UZ at = 0; at + sizeof(Elf64_Rela) <= table.size(); at += sizeof(Elf64_Rela)) {
        Elf64_Rela rela;
        memcpy(&rela, table.data() + at, sizeof rela);
        UZ index = ELF64_R_SYM(rela.r_info);
        U32 type = (U32)ELF64_R_TYPE(rela.r_info);
        if (type == R_X86_64_NONE) continue;
        UZ width = type == R_X86_64_64 || type == R_X86_64_PC64 ? 8 : 4;
        if (index >= part.targets.size() || rela.r_offset + width > elf.sections[section.sh_info].sh_size) return fail("the compiler's object file is malformed");
        const Target &target = part.targets[index];
        U64 where = group.address + place.offset + rela.r_offset;
        char *bytes = group.bytes.data() + place.offset + rela.r_offset;

        I64 value = 0;
        switch (type) {
        case R_X86_64_64: {
          U64 absolute = target.address + (U64)rela.r_addend;
          memcpy(bytes, &absolute, 8);
          continue;
        }
        case R_X86_64_PC64: {
          U64 relative = target.address + (U64)rela.r_addend - where;
          memcpy(bytes, &relative, 8);
          continue;
        }
        case R_X86_64_PC32:
        case R_X86_64_PLT32: {
          U64 to = type == R_X86_64_PLT32 && target.code ? target.code : target.address;
          value = (I64)(to + (U64)rela.r_addend - where);
          U8 symbol_type = ELF64_ST_TYPE(elf.symbols[index].st_info);
          bool call = type == R_X86_64_PLT32 || symbol_type == STT_FUNC;
          if (value != (I32)value && call) value = (I64)(stub_for(index) + (U64)rela.r_addend - where);
          break;
        }
        case R_X86_64_GOTPCREL:
        case R_X86_64_GOTPCRELX:
        case R_X86_64_REX_GOTPCRELX:
          value = (I64)(slot_for(index, false) + (U64)rela.r_addend - where);
          break;
        case R_X86_64_GOTTPOFF:
          if (!target.tls) return fail("a thread_local variable of a shared library is used");
          value = (I64)(slot_for(index, true) + (U64)rela.r_addend - where);
          break;
        case R_X86_64_TPOFF32:
          if (!target.tls) return fail("a thread_local variable of a shared library is used");
          value = (I64)target.address + rela.r_addend;
          break;
        case R_X86_64_32:
        case R_X86_64_32S:
          value = (I64)target.address + rela.r_addend;
          if (type == R_X86_64_32 && value >= 0 && value <= 0xffffffffll) value = (I32)(U32)value;
          break;
        default:
          return fail("the new code needs a relocation this linker doesn't do (" + std::to_string(type) + ")");
        }
        if (value != (I32)value) return fail("`" + std::string(elf.Name(elf.symbols[index])) + "` is too far away to reach");
        I32 narrow = (I32)value;
        memcpy(bytes, &narrow, 4);
      }
    }
  }

  // The first values, now that they're final. For a variable written to, they are the ones written.
  auto bytes_at = [&](U64 address, U64 size) {
    for (const Group &group : groups) {
      if (address >= group.address && address + size <= group.address + group.bytes.size()) return group.bytes.substr(address - group.address, size);
    }
    return std::string();
  };
  for (auto &[address, bytes] : output.changes.first_bytes) {
    U64 from = address;
    for (const auto &[write, expected] : writes) {
      if (write.to == address) from = write.from;
    }
    bytes = bytes_at(from, bytes.size());
  }

  // ---- The message.
  std::vector<U64> frames, constructors;
  std::vector<std::string> debug;
  for (UZ p = 0; p < parts.size(); p++) {
    const Part &part = parts[p];
    const Elf &elf = part.elf;
    if (part.eh_frame) frames.push_back(section_address(part, part.eh_frame));
    if (input.objects[p].constructors) {
      for (const std::string &name : *input.objects[p].constructors) {
        UZ index = 0;
        for (UZ i = 1; i < elf.symbols.size(); i++) {
          if (elf.symbols[i].st_shndx != SHN_UNDEF && elf.Name(elf.symbols[i]) == name) index = i;
        }
        if (!index) return fail("the live compiler left out a constructor");
        constructors.push_back(part.targets[index].code);
      }
    }
    // The debugger gets the object itself, told where its sections went.
    std::string copy = *input.objects[p].object;
    bool has_debug = false;
    for (UZ i = 0; i < elf.sections.size(); i++) {
      Elf64_Shdr section = elf.sections[i];
      has_debug |= elf.Name(section) == ".debug_info";
      if (part.places[i].group < 0) continue;
      section.sh_addr = section_address(part, i);
      memcpy(copy.data() + elf.header.e_shoff + i * sizeof section, &section, sizeof section);
    }
    if (has_debug) debug.push_back(std::move(copy));
  }

  LiveApply apply = {3, (U32)writes.size(), (U32)frames.size(), (U32)constructors.size(), (U32)redirects.size(), (U32)debug.size()};
  auto append = [&](const auto &value) { output.message.append((const char *)&value, sizeof value); };
  append(apply);
  for (const Group &group : groups) {
    append(LiveSegment{group.address, group.bytes.size(), group.prot, 0});
    output.message.append(group.bytes);
  }
  for (const auto &[write, expected] : writes) {
    append(write);
    output.message.append(expected);
  }
  for (U64 frame : frames) append(frame);
  for (U64 constructor : constructors) append(constructor);
  for (const LiveRedirect &redirect : redirects) append(redirect);
  for (const std::string &object : debug) {
    append((U64)object.size());
    output.message.append(object);
  }
  output.ok = true;
  return output;
}

#endif
