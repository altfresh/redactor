#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>
#include <string_view>
#include <cstring>

// A short string held in place, for formatting a label or a key without the
// heap. Text longer than the inline 511 bytes moves to `spill` (the heap)
// rather than being cut off or failing. Writing into `data` directly (with
// snprintf) is limited to those 512 bytes.
struct TempStringBuf
{
  char data[512];
  size_t len = 0;
  std::string spill; // the text, once it outgrows data; empty until then

  inline
  TempStringBuf()
  {
    data[0] = 0;
    len = 0;
  }

  inline
  TempStringBuf(std::string_view text)
  {
    data[0] = 0;
    append(text);
  }

  [[gnu::format(printf, 1, 2)]]
  static inline
  auto Fmt(const char *fmt, ...) -> TempStringBuf
  {
    TempStringBuf buf;
    va_list va, again;
    va_start(va, fmt);
    va_copy(again, va);
    int n = vsnprintf(buf.data, sizeof(buf.data), fmt, va);
    va_end(va);
    if (n >= (int)sizeof(buf.data)) {
      buf.spill.resize((size_t)n);
      vsnprintf(buf.spill.data(), (size_t)n + 1, fmt, again);
    }
    va_end(again);
    buf.len = n > 0 ? (size_t)n : 0;
    if (n < 0) buf.data[0] = 0;
    return buf;
  }

  inline bool spilled() const { return !spill.empty(); }

  inline char *c_str() { return spilled() ? spill.data() : data; }
  inline const char *c_str() const { return spilled() ? spill.c_str() : data; }

  inline operator std::string_view() const { return view(); }
  inline std::string_view view() const { return std::string_view(c_str(), len); }

  inline size_t size() const { return len; }
  inline bool empty() const { return len == 0; }

  inline void clear()
  {
    spill.clear();
    data[0] = 0;
    len = 0;
  }

  inline void append(std::string_view text)
  {
    if (!spilled() && len + text.size() < sizeof(data)) {
      memcpy(data + len, text.data(), text.size());
      len += text.size();
      data[len] = 0;
      return;
    }
    if (!spilled()) spill.assign(data, len);
    spill.append(text);
    len = spill.size();
  }

  inline TempStringBuf &operator+=(std::string_view text)
  {
    append(text);
    return *this;
  }

  inline bool operator==(std::string_view other) const
  {
    return view() == other;
  }

  inline bool operator!=(std::string_view other) const
  {
    return view() != other;
  }
};
