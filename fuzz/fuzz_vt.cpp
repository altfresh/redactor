// The terminal's escape-sequence parser: bytes a program in the terminal
// (or a remote shell) writes. Two writes with a resize between them, so state
// carried across writes and across a resize is exercised.
#include "Terminal/VtWindow.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
  if (size < 5) return 0;
  I16 w = (I16)(1 + data[0] % 240), h = (I16)(1 + data[1] % 100);
  I16 w2 = (I16)(1 + data[2] % 240), h2 = (I16)(1 + data[3] % 100);
  std::vector<U8> bytes(data + 5, data + size);
  size_t split = bytes.empty() ? 0 : data[4] % (bytes.size() + 1);

  VtWindow vt(w, h);
  vt.Write(std::span<U8>(bytes.data(), split));
  vt.Resize(w2, h2);
  vt.Write(std::span<U8>(bytes.data() + split, bytes.size() - split));
  vt.Flush();
  return 0;
}
