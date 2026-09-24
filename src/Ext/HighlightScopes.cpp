#include "HighlightScopes.hpp"

void HighlightScopes::Register(std::string_view scope, HighlightStyle style)
{
  this->styles.push_back(style);
  this->id_map[std::string(scope)] = this->styles.size();
}

auto HighlightScopes::Map(std::string_view scope) const -> Id
{
  std::string key(scope);
  if (this->id_map.contains(key)) {
    return this->id_map.at(std::string(scope));
  }
  return 0;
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
  return this->id_map.contains(std::string(scope));
}
