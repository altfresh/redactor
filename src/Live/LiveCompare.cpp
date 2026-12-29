#include "LiveCompare.hpp"

#include <algorithm>
#include <unordered_map>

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
    for (UZ k = 0; k < was.size(); k++) {
      if (successor[k] == now.size()) { match.left_behind++; continue; }
      match.ids[now[successor[k]]] = before[was[k]].id;
      taken[successor[k]] = true;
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
