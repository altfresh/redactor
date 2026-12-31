#pragma once

#include <cstdint>
#include <random>
#include <string>

// A new secret (an auth token, a session id): 128 bits as 32 hex digits. Every
// bit comes from the system's random source. Not a generator seeded from it:
// std::mt19937_64 gen(rd()) takes 32 bits, so however long its output is, it
// can only be one of 2^32 tokens.
inline std::string RandomToken()
{
  static constexpr char digits[] = "0123456789abcdef";
  std::random_device rd;
  std::string token;
  token.reserve(32);
  for (int word = 0; word < 4; word++) {
    std::uint32_t bits = rd();
    for (int i = 0; i < 8; i++, bits >>= 4) token += digits[bits & 0xF];
  }
  return token;
}
