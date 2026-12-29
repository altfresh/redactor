#include "LiveCompare.hpp"

#include <algorithm>

std::string GuardedVariable(std::string_view guard)
{
  std::string_view name = guard.substr(4);
  // One in no namespace isn't mangled, and is told by nothing coming after it.
  UZ digits = 0, length = 0;
  while (digits < name.size() && name[digits] >= '0' && name[digits] <= '9') length = length * 10 + (UZ)(name[digits++] - '0');
  if (digits && digits + length == name.size()) return std::string(name.substr(digits));
  return "_Z" + std::string(name);
}

static std::string Shown(const std::string &name) { return name.substr(0, name.find('\x1f')); }

// Types can still share a name: those in two blocks of a function, for one.
template <class T> static std::unordered_map<std::string_view, std::vector<const T *>> ByName(const std::vector<T> &list)
{
  std::unordered_map<std::string_view, std::vector<const T *>> groups;
  for (const T &item : list) groups[item.name].push_back(&item);
  return groups;
}

static std::string CompareRecord(const RecordInfo &was, const RecordInfo &now)
{
  std::string name = Shown(now.name);
  std::string start = "the layout of `" + name + "` changed";
  std::string end = ", and objects made before have the old one";
  // Fields first: they say it best.
  std::unordered_map<std::string_view, const FieldInfo *> old_fields;
  for (const FieldInfo &field : was.fields) old_fields.emplace(field.name, &field);
  for (const FieldInfo &field : now.fields) {
    auto old = old_fields.find(field.name);
    if (old != old_fields.end() && !field.name.empty()) {
      if (old->second->type != field.type) return start + " (`" + field.name + "` was `" + old->second->type + "`)" + end;
      if (old->second->offset != field.offset && was.fields.size() == now.fields.size()) return start + " (`" + field.name + "` moved)" + end;
    } else if (now.fields.size() > was.fields.size()) {
      return start + " (`" + field.name + "` was added)" + end;
    }
  }
  if (now.fields.size() < was.fields.size()) {
    for (const FieldInfo &field : was.fields) {
      if (std::none_of(now.fields.begin(), now.fields.end(), [&](const FieldInfo &f) { return f.name == field.name; })) {
        return start + " (`" + field.name + "` was removed)" + end;
      }
    }
  }
  // A field with another name is the old one if it's in its place.
  bool same = now.fields.size() == was.fields.size();
  for (UZ i = 0; same && i < now.fields.size(); i++) {
    same = now.fields[i].type == was.fields[i].type && now.fields[i].offset == was.fields[i].offset;
  }
  if (!same) return start + end;
  if (now.layout != was.layout) {
    return now.is_dynamic || was.is_dynamic ? "the virtual functions or bases of `" + name + "` changed" + end : start + end;
  }
  return {};
}

std::string CompareRecords(const std::vector<RecordInfo> &before, const std::vector<RecordInfo> &after)
{
  auto old_records = ByName(before), new_records = ByName(after);
  for (const RecordInfo &record : after) { // in order, so the reason is always the same one
    auto group = new_records.find(record.name);
    if (group->second[0] != &record) continue;
    const auto &now = group->second;
    auto found = old_records.find(record.name);
    if (found == old_records.end()) continue;
    const auto &was = found->second;
    if (was.size() == now.size()) {
      for (UZ i = 0; i < now.size(); i++) {
        if (std::string why = CompareRecord(*was[i], *now[i]); !why.empty()) return why;
      }
      continue;
    }
    // Which is which can't be told, so none may be unlike what there was.
    for (const RecordInfo *one : now) {
      if (std::any_of(was.begin(), was.end(), [&](const RecordInfo *old) { return CompareRecord(*old, *one).empty(); })) continue;
      return "there are " + std::to_string(now.size()) + " types called `" + Shown(record.name) + "` where there were " + std::to_string(was.size()) +
             ", and which of them have changed can't be told";
    }
  }
  return {};
}

// `COUNT` at the end of an enum moves whenever a value is added before it.
static bool CountsValues(std::string_view name)
{
  std::string lower;
  for (char c : name) lower += c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
  for (const char *word : {"count", "max", "last", "num", "size", "end", "total", "sentinel"}) {
    if (lower.find(word) != std::string::npos) return true;
  }
  return false;
}

std::string CompareEnums(const std::vector<EnumInfo> &before, const std::vector<EnumInfo> &after)
{
  // By enumerator, not by enum: an unnamed one can have been split, or got another first value.
  struct Value { I64 value; bool is_last; };
  auto values_of = [](const std::vector<const EnumInfo *> &enums) {
    std::unordered_map<std::string_view, std::vector<Value>> values;
    for (const EnumInfo *e : enums) {
      for (UZ i = 0; i < e->values.size(); i++) values[e->values[i].first].push_back({e->values[i].second, i + 1 == e->values.size()});
    }
    return values;
  };
  auto old_enums = ByName(before), new_enums = ByName(after);
  for (const EnumInfo &e : after) {
    auto group = new_enums.find(e.name);
    auto found = old_enums.find(e.name);
    if (group->second[0] != &e || found == old_enums.end()) continue;
    auto old_values = values_of(found->second), new_values = values_of(group->second);
    for (const EnumInfo *one : group->second) {
      for (const auto &[name, ignored] : one->values) {
        auto old = old_values.find(name);
        if (old == old_values.end()) continue;
        const std::vector<Value> &was = old->second, &now = new_values[name];
        for (UZ i = 0; i < now.size(); i++) {
          auto same = [&](const Value &v) { return v.value == now[i].value || (v.is_last && now[i].is_last && CountsValues(name)); };
          // Two in blocks of one function: in order, or if one came or went, any.
          if (was.size() == now.size() ? same(was[i]) : std::any_of(was.begin(), was.end(), same)) continue;
          return "`" + name + "` in `" + Shown(e.name) + "` was " + std::to_string(was[std::min(i, was.size() - 1)].value) + " and is now " + std::to_string(now[i].value) +
                 ", and what the program has in memory may have the old value";
        }
      }
    }
  }
  return {};
}

std::string CompareStatics(const std::vector<VariableInfo> &before, const std::vector<VariableInfo> &after)
{
  std::unordered_map<std::string_view, std::vector<const VariableInfo *>> old_statics, new_statics;
  for (const VariableInfo &variable : before) old_statics[variable.name].push_back(&variable);
  for (const VariableInfo &variable : after) new_statics[variable.name].push_back(&variable);
  for (const auto &[name, now] : new_statics) {
    auto found = old_statics.find(name);
    if (found == old_statics.end()) continue;
    const std::vector<const VariableInfo *> &was = found->second;
    if (was.size() != now.size()) return "there are " + std::to_string(now.size()) + " static variables called `" + now[0]->spelled + "` in a function that had " + std::to_string(was.size()) + ", and which is which can't be told";
    for (UZ i = 0; i < std::min(was.size(), now.size()); i++) {
      if (was[i]->type != now[i]->type) return "the type of the static variable `" + now[i]->spelled + "` changed";
      if (was[i]->dynamic_init != now[i]->dynamic_init) {
        return "the static variable `" + now[i]->spelled + "` is initialized another way, and the running one may have its value already";
      }
    }
  }
  return {};
}

UnitPlan CompareUnits(const UnitSummary &before, const UnitSummary &after, const CompareContext &context)
{
  UnitPlan plan;
  auto refuse = [&](std::string why) {
    plan.refusal = std::move(why);
    plan.symbols.clear();
    return plan;
  };

  std::string types = CompareRecords(before.records, after.records);
  if (types.empty()) types = CompareEnums(before.enums, after.enums);
  if (!types.empty()) {
    // A type inside a function goes by the function's mangled name.
    if (UZ from = types.find("`_Z"); from != std::string::npos) {
      UZ end = types.find("::", from);
      if (end != std::string::npos) types.replace(from + 1, end - from - 1, context.demangle(types.substr(from + 1, end - from - 1)));
    }
    return refuse(types);
  }
  if (std::string why = CompareStatics(before.statics, after.statics); !why.empty()) return refuse(why);
  for (const FunctionInfo &now : after.functions) {
    if (!now.name.starts_with("_ZTW")) continue; // gets at a thread_local variable with an initializer
    if (std::any_of(before.functions.begin(), before.functions.end(), [&](const FunctionInfo &was) { return was.name == now.name; })) continue;
    return refuse("code uses the " + context.demangle(now.name).replace(0, std::string_view("thread-local wrapper routine for ").size(), "thread_local variable `") + "` for the first time, and threads that run already wouldn't initialize it");
  }
  if (before.startup != after.startup) return refuse("code that only runs when the program starts was added or changed");

  // ---- Variables
  std::unordered_map<std::string_view, const VariableInfo *> old_variables;
  for (const VariableInfo &variable : before.variables) old_variables.emplace(variable.name, &variable);
  std::unordered_set<std::string_view> new_variables;
  for (const VariableInfo &now : after.variables) {
    new_variables.insert(now.name);
    bool local = now.linkage == LiveLinkage::LOCAL;
    std::string shown = now.spelled.empty() ? context.demangle(now.name) : now.spelled;
    auto found = old_variables.find(now.name);
    if (found == old_variables.end()) {
      if (now.is_thread_local) return refuse("the thread_local variable `" + shown + "` was added");
      if (!local && context.done_already(now.name)) continue;
      if (!local && context.live_elsewhere(now.name)) {
        if (now.linkage == LiveLinkage::STRONG) return refuse("`" + shown + "` is already defined in another file");
        continue;
      }
      plan.symbols[now.name] = SymbolAction::FRESH;
      if (!now.init_function.empty()) plan.constructors.push_back(now.init_function);
      else if (now.dynamic_init && !now.in_function) return refuse("can't tell what initializes `" + shown + "`");
      continue;
    }
    const VariableInfo &was = *found->second;
    if (was.linkage != now.linkage) return refuse("`" + shown + "` changed between static and shared");
    if (was.is_thread_local || now.is_thread_local) {
      if (was.is_thread_local != now.is_thread_local || was.type != now.type || was.size != now.size || was.init != now.init || was.dynamic_init != now.dynamic_init) {
        return refuse("the thread_local variable `" + shown + "` changed");
      }
      continue;
    }
    if (was.dynamic_init != now.dynamic_init) {
      return refuse("`" + shown + "` is initialized another way, and the running one has its value already");
    }
    bool same_type = was.type == now.type && was.size == now.size && was.constant == now.constant;
    if (same_type && was.init == now.init) continue;
    if (!same_type && !(was.constant && now.constant)) return refuse("the type of `" + shown + "` changed");
    if (now.name.starts_with("_ZTV") || now.name.starts_with("_ZTT") || now.name.starts_with("_ZTC")) {
      return refuse("the virtual functions changed (" + shown + "), and objects made before have the old ones");
    }
    if (!local && context.done_already(now.name)) continue;
    if (!local && context.earlier_elsewhere(now.name)) continue;
    if (now.constant && !same_type) {
      // Every function that uses it is recompiled with it (its size is part of their hash) if they are
      // all in units that saw the change; what other units declare without its size isn't.
      if (now.linkage == LiveLinkage::STRONG) return refuse("the size of `" + shown + "`, which other files use, changed");
      plan.symbols[now.name] = SymbolAction::FRESH;
      continue;
    }
    plan.symbols[now.name] = now.constant ? SymbolAction::WRITE : SymbolAction::WRITE_IF_UNTOUCHED;
    if (!now.constant) plan.notes.push_back("`" + shown + "` still had its first value and got the new one");
  }
  for (const VariableInfo &was : before.variables) {
    if (new_variables.contains(was.name)) continue;
    std::string shown = was.spelled.empty() ? context.demangle(was.name) : was.spelled;
    if (was.never_used && !was.init_function.empty()) return refuse("`" + shown + "` was removed, and what its constructor did when the program started can't be undone");
    if (was.linkage == LiveLinkage::STRONG) plan.gone.push_back(was.name);
  }

  // ---- Functions
  std::unordered_map<std::string_view, const FunctionInfo *> old_functions;
  for (const FunctionInfo &function : before.functions) old_functions.emplace(function.name, &function);
  std::unordered_set<std::string_view> new_functions;
  auto take = [&](const FunctionInfo &function, SymbolAction action) {
    plan.symbols[function.name] = action;
    if (!function.alias_of.empty()) plan.symbols.emplace(function.alias_of, action);
    else plan.changed.push_back(function.name);
  };
  for (const FunctionInfo &now : after.functions) {
    new_functions.insert(now.name);
    bool local = now.linkage == LiveLinkage::LOCAL;
    auto found = old_functions.find(now.name);
    if (found != old_functions.end() && found->second->hash == now.hash && found->second->type == now.type && found->second->alias_of == now.alias_of) continue;
    if (now.name == "main") {
      if (found != old_functions.end() && found->second->loose == now.loose) {
        plan.notes.push_back("main keeps its old line numbers");
        continue;
      }
      return refuse("main changed, and it has been running since the program started");
    }
    if (!local && context.done_already(now.name)) continue;
    if (found == old_functions.end()) {
      if (!local && context.live_elsewhere(now.name)) {
        if (now.linkage == LiveLinkage::STRONG) return refuse("`" + context.demangle(now.name) + "` is already defined in another file");
        continue;
      }
      // If the program has one it's from another file it moved out of, or from before it was removed:
      // code that calls it by that address should get this one. (Without one, it's just added.)
      take(now, local ? SymbolAction::FRESH : SymbolAction::REPLACE);
      continue;
    }
    if (!local && context.earlier_elsewhere(now.name)) continue; // a build would take that one too
    // With other parameters under the same name, old code still running needs the old one.
    take(now, found->second->type == now.type ? SymbolAction::REPLACE : SymbolAction::FRESH);
  }
  for (const FunctionInfo &was : before.functions) {
    if (new_functions.contains(was.name)) continue;
    if (was.linkage == LiveLinkage::STRONG) plan.gone.push_back(was.name);
  }
  return plan;
}

LambdaMatch MatchLambdas(const std::vector<LambdaInfo> &before, const std::vector<LambdaInfo> &after, U64 &next_id)
{
  LambdaMatch match;
  match.ids.resize(after.size());
  std::unordered_map<std::string_view, std::vector<UZ>> old_lists, new_lists;
  for (UZ i = 0; i < before.size(); i++) old_lists[before[i].context].push_back(i);
  for (UZ i = 0; i < after.size(); i++) new_lists[after[i].context].push_back(i);

  for (const auto &[context, now] : new_lists) {
    const std::vector<UZ> &was = old_lists[context];
    auto same = [&](UZ i, UZ j) { return before[was[i]].shape == after[now[j]].shape && before[was[i]].body == after[now[j]].body; };
    // The longest common subsequence: the lambdas that are as they were.
    UZ columns = now.size() + 1;
    std::vector<U32> length((was.size() + 1) * columns, 0);
    for (UZ i = was.size(); i-- > 0;) {
      for (UZ j = now.size(); j-- > 0;) {
        length[i * columns + j] = same(i, j) ? length[(i + 1) * columns + j + 1] + 1 : std::max(length[(i + 1) * columns + j], length[i * columns + j + 1]);
      }
    }
    std::vector<UZ> successor(was.size(), now.size());
    UZ i = 0, j = 0;
    while (i < was.size() || j < now.size()) {
      UZ from_i = i, from_j = j;
      while (i < was.size() && j < now.size() && !same(i, j)) {
        if (length[(i + 1) * columns + j] >= length[i * columns + j + 1]) i++;
        else j++;
      }
      if (i == was.size() || j == now.size()) { i = was.size(); j = now.size(); }
      // Between those: as many as before, each with the shape of the one in its place, are those edited.
      bool edited = i - from_i == j - from_j;
      for (UZ k = 0; edited && k < i - from_i; k++) edited = before[was[from_i + k]].shape == after[now[from_j + k]].shape;
      for (UZ k = 0; edited && k < i - from_i; k++) successor[from_i + k] = from_j + k;
      if (i < was.size()) successor[i++] = j++;
    }
    std::vector<bool> taken(now.size(), false);
    match.changed |= was.size() != now.size();
    for (UZ k = 0; k < was.size(); k++) {
      if (successor[k] == now.size()) { match.left_behind++; match.changed = true; continue; }
      match.ids[now[successor[k]]] = before[was[k]].id;
      taken[successor[k]] = true;
      match.changed |= successor[k] != k;
    }
    for (UZ k = 0; k < now.size(); k++) {
      if (!taken[k]) match.ids[now[k]] = "U" + std::to_string(next_id++);
    }
  }
  for (const auto &[context, was] : old_lists) {
    if (!new_lists.contains(context)) match.left_behind += (int)was.size();
  }
  return match;
}
