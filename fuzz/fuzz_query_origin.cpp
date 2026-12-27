// The two parsers in front of the server's socket: the ?token= query
// parameter and the Origin allowlist.
#include "Basics/QueryParam.hpp"
#include "Redactor/RedactorServer.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
  std::string_view in((const char *)data, size);
  // A value QueryParam returns is a "token=" pair of the query, after '?'.
  if (auto v = QueryParam(in, "token")) {
    size_t q = in.find('?');
    std::string pair = "token=" + std::string(*v);
    if (q == std::string_view::npos || in.find(pair, q) == std::string_view::npos) {
      if (!v->empty() || in.find("token", q) == std::string_view::npos) __builtin_trap();
    }
  }
  static RedactorServer *srv = new RedactorServer();
  bool usable = RedactorServer::IsUsableOrigin(in);
  bool allowed = srv->OriginAllowed(in);
  // A usable origin is http(s): with no list, allowing it means the host is
  // exactly 127.0.0.1, localhost or [::1], with at most a :port and a "/".
  if (usable && allowed) {
    std::string s(in);
    for (char &c : s) c = (char)tolower((unsigned char)c);
    if (!s.empty() && s.back() == '/') s.pop_back();
    size_t sep = s.find("://");
    std::string rest = s.substr(sep + 3);
    bool ok = false;
    for (const char *host : {"127.0.0.1", "localhost", "[::1]"}) {
      std::string h = host;
      if (rest.compare(0, h.size(), h) != 0) continue;
      std::string port = rest.substr(h.size());
      bool digits = port.size() > 1 && port[0] == ':';
      for (size_t i = 1; digits && i < port.size(); i++) digits = port[i] >= '0' && port[i] <= '9';
      if (port.empty() || digits) ok = true;
    }
    if (!ok) __builtin_trap();
  }
  return 0;
}
