#pragma once

#include <string>
#include <vector>
#include <optional>
#include <span>
#include "Basics/Types.hpp"

// Plain base64 (RFC 4648 with padding) — used to carry arbitrary file bytes
// inside a JSON string, e.g. RedactorServer's fs.readFile/fs.writeFile.
namespace Base64
{
  auto Encode(std::span<const U8> data) -> std::string;
  auto Decode(std::string_view text) -> std::optional<std::vector<U8>>;
}
