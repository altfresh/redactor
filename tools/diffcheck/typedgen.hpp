// typedgen.hpp — type-directed input decoding, value comparison, and rendering
// for the differential harness. Included once, outside the Old/New namespaces.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
#include <type_traits>

namespace dc {

// ---- Reader: consume a raw byte buffer into typed values ------------------
// Deterministic and total: when bytes run out it yields zeros, so the same
// input always decodes the same way (needed for replay + minimisation).
struct Reader {
  const uint8_t *p; size_t n; size_t i = 0;
  // Owns the backing storage for every string_view / char* it hands out, so
  // the views stay valid for the whole call.
  std::vector<std::string> pool;
  Reader(const uint8_t *d, size_t len) : p(d), n(len) {}

  uint8_t byte() { return i < n ? p[i++] : 0; }
  template <class T> T uint_() {
    T v = 0; for (size_t k = 0; k < sizeof(T); k++) v = (T)((v << 8) | byte()); return v;
  }
  bool boolean() { return byte() & 1; }
  int8_t   i8()  { return (int8_t)byte(); }
  uint8_t  u8()  { return byte(); }
  int16_t  i16() { return (int16_t)uint_<uint16_t>(); }
  uint16_t u16() { return uint_<uint16_t>(); }
  int32_t  i32() { return (int32_t)uint_<uint32_t>(); }
  uint32_t u32() { return uint_<uint32_t>(); }
  int64_t  i64() { return (int64_t)uint_<uint64_t>(); }
  uint64_t u64() { return uint_<uint64_t>(); }
  float    f32() { uint32_t b = u32(); float f; std::memcpy(&f, &b, 4); return f; }
  double   f64() { uint64_t b = u64(); double d; std::memcpy(&d, &b, 8); return d; }

  // A length-prefixed byte string. Length is one byte (0..min(255,remaining)),
  // so most of the buffer is the content and the fuzzer can grow it freely.
  std::string_view str() {
    size_t want = byte();
    std::string s;
    for (size_t k = 0; k < want; k++) s.push_back((char)byte());
    pool.push_back(std::move(s));
    return std::string_view(pool.back());
  }
  // A NUL-terminated C string (same bytes as str(), plus a terminator).
  const char *cstr(size_t *out_len = nullptr) {
    std::string_view v = str();
    if (out_len) *out_len = v.size();
    return pool.back().c_str();
  }
};

// ---- comparison: are two observed results behaviourally identical? --------
inline bool eq(bool a, bool b) { return a == b; }
template <class T>
std::enable_if_t<std::is_integral_v<T>, bool> eq(T a, T b) { return a == b; }
// floats/doubles: bit-exact, so +0/-0 and NaN payloads count as real diffs.
inline bool eq(float a, float b)  { uint32_t x,y; std::memcpy(&x,&a,4); std::memcpy(&y,&b,4); return x==y; }
inline bool eq(double a, double b){ uint64_t x,y; std::memcpy(&x,&a,8); std::memcpy(&y,&b,8); return x==y; }
inline bool eq(const std::string &a, const std::string &b) { return a == b; }
inline bool eq(std::string_view a, std::string_view b) { return a == b; }
template <class A, class B>
bool eq(const std::vector<std::pair<A,B>> &a, const std::vector<std::pair<A,B>> &b) {
  if (a.size() != b.size()) return false;
  for (size_t k = 0; k < a.size(); k++) if (a[k] != b[k]) return false;
  return true;
}

// ---- rendering: show an input/output in a replayable, readable form -------
inline std::string esc(std::string_view s) {
  std::string o; char b[8];
  for (unsigned char c : s) {
    if (c=='\r') o+="\\r"; else if (c=='\n') o+="\\n"; else if (c=='\t') o+="\\t";
    else if (c=='\\') o+="\\\\"; else if (c<32||c>126){ std::snprintf(b,8,"\\x%02x",c); o+=b; }
    else o+=(char)c;
  }
  return o;
}
// JSON-safe escaping of an already-display string (escape \ and " and controls).
inline std::string jesc(const std::string &s) {
  std::string o; char b[8];
  for (unsigned char c : s) {
    if (c=='"') o+="\\\""; else if (c=='\\') o+="\\\\";
    else if (c<0x20){ std::snprintf(b,8,"\\u%04x",c); o+=b; }
    else o+=(char)c;
  }
  return o;
}
inline std::string show(bool v){ return v?"true":"false"; }
template <class T>
std::enable_if_t<std::is_integral_v<T>, std::string> show(T v){ return std::to_string((long long)v); }
inline std::string show(unsigned long long v){ return std::to_string(v); }
inline std::string show(float v){ char b[32]; std::snprintf(b,32,"%.9g",(double)v); return b; }
inline std::string show(double v){ char b[40]; std::snprintf(b,40,"%.17g",v); return b; }
inline std::string show(const std::string &v){ return "\""+esc(v)+"\""; }
inline std::string show(std::string_view v){ return "\""+esc(v)+"\""; }
inline std::string show(const char *v){ return v? "\""+esc(v)+"\"" : "(null)"; }
template <class A, class B>
std::string show(const std::vector<std::pair<A,B>> &v){
  std::string o="["; for (size_t k=0;k<v.size();k++){ if(k)o+=","; o+="("+show(v[k].first)+","+show(v[k].second)+")"; } return o+"]";
}

} // namespace dc
