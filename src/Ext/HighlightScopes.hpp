#pragma once

#include "Basics/Types.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct HighlightStyle
{
  Rgba color;
  // Weight/shape of the token, a second axis beyond color: it lets classes stay
  // apart where colors are close (notably e-ink grayscale). The renderer picks a
  // bold/italic font face when it can; faux otherwise.
  bool bold = false;
  bool italic = false;
};

// Packed into a Segmenter cell / TextSeg so a run carries its weight alongside
// its color: bit 0 bold, bit 1 italic.
enum : U8 { kSegStyleBold = 1, kSegStyleItalic = 2 };
inline U8 SegStyleBits(const HighlightStyle &s)
{
  return (U8)((s.bold ? kSegStyleBold : 0) | (s.italic ? kSegStyleItalic : 0));
}

// Transparent, so a scope name looks up without first copying it into a string.
struct ScopeNameHash : std::hash<std::string_view>
{
  using is_transparent = void;
};

struct HighlightScopes
{
  using Id = I32;

  std::vector<HighlightStyle> styles;
  std::unordered_map<std::string, Id, ScopeNameHash, std::equal_to<>> id_map;

  void Register(std::string_view scope, HighlightStyle style);
  // Sets the weight/shape of an already-registered scope (no-op if absent).
  void SetStyle(std::string_view scope, bool bold, bool italic);
  auto Map(std::string_view scope) const -> Id ;
  auto HasScope(std::string_view scope) const -> bool;
  auto Get(Id id) const -> std::optional<HighlightStyle>;
  auto GetOr(Id id, HighlightStyle alt) const -> HighlightStyle;
};