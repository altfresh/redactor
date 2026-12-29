#include "HighlightScopes.hpp"

void HighlightScopes::Register(std::string_view scope, HighlightStyle style)
{
  this->styles.push_back(style);
  this->id_map[std::string(scope)] = this->styles.size();
}

void HighlightScopes::SetStyle(std::string_view scope, bool bold, bool italic)
{
  Id id = this->Map(scope);
  if (id == 0 || id > (Id)this->styles.size()) return;
  this->styles.at(id - 1).bold = bold;
  this->styles.at(id - 1).italic = italic;
}

auto HighlightScopes::Map(std::string_view scope) const -> Id
{
  auto it = this->id_map.find(scope);
  return it == this->id_map.end() ? 0 : it->second;
}

auto HighlightScopes::Get(Id id) const -> std::optional<HighlightStyle>
{
  if (id==0 || id>(Id)this->styles.size())
    return std::nullopt;
  return this->styles.at(id-1);
}

auto HighlightScopes::GetOr(Id id, HighlightStyle alt) const -> HighlightStyle
{
  if (id==0 || id>(Id)this->styles.size())
    return alt;
  return this->styles.at(id-1);
}

auto HighlightScopes::HasScope(std::string_view scope) const -> bool
{
  return this->id_map.contains(scope);
}
