#pragma once
// A raw WebSocket client for attack tests: it writes the upgrade request and
// its frames in one go, as an attacker pipelining them would, which
// ix::WebSocket can't do. POSIX only.
#ifndef _WIN32
#include "Basics/Types.hpp"
#include <arpa/inet.h>
#include <cassert>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>

// A client frame: FIN, the opcode, masked as RFC 6455 requires of a client.
static inline std::string ClientFrame(U8 opcode, const std::string &payload)
{
  std::string f;
  f += (char)(0x80 | opcode);
  if (payload.size() < 126) {
    f += (char)(0x80 | payload.size());
  } else {
    f += (char)(0x80 | 126);
    f += (char)((payload.size() >> 8) & 0xff);
    f += (char)(payload.size() & 0xff);
  }
  const U8 mask[4] = {0x12, 0x34, 0x56, 0x78};
  for (U8 m : mask) f += (char)m;
  for (UZ i = 0; i < payload.size(); i++) f += (char)(payload[i] ^ mask[i % 4]);
  return f;
}

// The upgrade for `path` with extra headers, then `frames`, in one write to
// 127.0.0.1:port. Returns what the server sent back within about two seconds.
static inline std::string SendPipelined(int port, const std::string &path,
                                        const std::vector<std::pair<std::string, std::string>> &headers,
                                        const std::string &frames)
{
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons((uint16_t)port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(connect(fd, (sockaddr *)&addr, sizeof(addr)) == 0);
  std::string req = "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                    "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n";
  for (const auto &[name, value] : headers) req += name + ": " + value + "\r\n";
  req += "\r\n" + frames;
  assert(send(fd, req.data(), req.size(), 0) == (ssize_t)req.size());
  timeval tv{0, 200 * 1000};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  std::string got;
  char buf[4096];
  for (int i = 0; i < 10; i++) {
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) break;
    got.append(buf, (UZ)n);
  }
  close(fd);
  return got;
}
#endif
