#pragma once

#include <cstddef>
#include <string_view>

// Compares a supplied secret (an auth token) with the expected one. Not ==:
// how long that takes says how many leading characters matched, which
// matters once a port is reachable from other processes or machines.
inline bool SameToken(std::string_view supplied, std::string_view expected)
{
  unsigned char diff = supplied.size() == expected.size() ? 0 : 1;
  for (std::size_t i = 0; i < expected.size(); i++) {
    diff |= (unsigned char)(expected[i] ^ (i < supplied.size() ? supplied[i] : 0));
  }
  return diff == 0;
}
