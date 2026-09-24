#include "Base64.hpp"

namespace Base64
{

static const char kAlphabet[] =
  "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
  "abcdefghijklmnopqrstuvwxyz"
  "0123456789+/";

auto Encode(std::span<const U8> data) -> std::string
{
  std::string out;
  out.reserve(((data.size() + 2) / 3) * 4);

  UZ i = 0;
  for (; i + 3 <= data.size(); i += 3) {
    U32 chunk = (U32(data[i]) << 16) | (U32(data[i + 1]) << 8) | U32(data[i + 2]);
    out.push_back(kAlphabet[(chunk >> 18) & 0x3F]);
    out.push_back(kAlphabet[(chunk >> 12) & 0x3F]);
    out.push_back(kAlphabet[(chunk >> 6) & 0x3F]);
    out.push_back(kAlphabet[chunk & 0x3F]);
  }

  UZ remaining = data.size() - i;
  if (remaining == 1) {
    U32 chunk = U32(data[i]) << 16;
    out.push_back(kAlphabet[(chunk >> 18) & 0x3F]);
    out.push_back(kAlphabet[(chunk >> 12) & 0x3F]);
    out.push_back('=');
    out.push_back('=');
  } else if (remaining == 2) {
    U32 chunk = (U32(data[i]) << 16) | (U32(data[i + 1]) << 8);
    out.push_back(kAlphabet[(chunk >> 18) & 0x3F]);
    out.push_back(kAlphabet[(chunk >> 12) & 0x3F]);
    out.push_back(kAlphabet[(chunk >> 6) & 0x3F]);
    out.push_back('=');
  }

  return out;
}

// -1 for chars outside the alphabet (including padding/whitespace), decoded lazily below.
static auto DecodeChar(char c) -> I32
{
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

auto Decode(std::string_view text) -> std::optional<std::vector<U8>>
{
  std::vector<U8> out;
  out.reserve((text.size() / 4) * 3);

  I32 vals[4];
  int count = 0;
  for (char c : text) {
    if (c == '=' || c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
    I32 v = DecodeChar(c);
    if (v < 0) return std::nullopt; // invalid character
    vals[count++] = v;
    if (count == 4) {
      U32 chunk = (U32(vals[0]) << 18) | (U32(vals[1]) << 12) | (U32(vals[2]) << 6) | U32(vals[3]);
      out.push_back(U8((chunk >> 16) & 0xFF));
      out.push_back(U8((chunk >> 8) & 0xFF));
      out.push_back(U8(chunk & 0xFF));
      count = 0;
    }
  }

  if (count == 1) return std::nullopt; // a single leftover sextet can't decode to a whole byte
  if (count == 2) {
    U32 chunk = (U32(vals[0]) << 18) | (U32(vals[1]) << 12);
    out.push_back(U8((chunk >> 16) & 0xFF));
  } else if (count == 3) {
    U32 chunk = (U32(vals[0]) << 18) | (U32(vals[1]) << 12) | (U32(vals[2]) << 6);
    out.push_back(U8((chunk >> 16) & 0xFF));
    out.push_back(U8((chunk >> 8) & 0xFF));
  }

  return out;
}

}
