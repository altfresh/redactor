#pragma once

#include "Basics/Threads.hpp"

// The web build's WebSocket, for RemoteClient. Only the threaded web build
// (REDACTOR_WEB_THREADS) has it: RemoteClient::Call waits for its answer, and
// a browser delivers a socket's messages on the thread that owns the socket,
// so that can't be the one waiting. The socket lives on a worker thread of its
// own, which is what RemoteClient already expects of ixwebsocket.
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
#define REDACTOR_WEB_SOCKET 1

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <pthread.h>

struct WebSocketThread
{
  enum class Event {
    OPEN,
    MESSAGE, // text: the message
    CLOSE,   // text: the reason, code: the close code
    ERROR,
  };
  // Runs on the socket's thread.
  using EventFn = std::function<void(Event event, std::string_view text, int code)>;

  // The server's "Unauthorized token": trying again with the same one is no use.
  static constexpr int kCloseUnauthorized = 4001;

  WebSocketThread() = default;
  ~WebSocketThread() { Stop(); }
  WebSocketThread(const WebSocketThread &) = delete;
  WebSocketThread &operator=(const WebSocketThread &) = delete;

  // Starts the thread, which connects and, when the connection drops (other
  // than by kCloseUnauthorized), connects again after 1 to 5 seconds.
  bool Start(std::string url, EventFn on_event);

  // From any thread. Dropped if the socket isn't open when its turn comes.
  void SendText(std::string text);

  // Closes the socket and joins the thread: no event runs after it returns.
  // Not from the socket's thread.
  void Stop();

  // What follows is the implementation's.
  std::string url;
  EventFn on_event;
  pthread_t thread{};
  bool started = false;
  std::mutex outbox_mtx;
  std::vector<std::string> outbox; // under outbox_mtx, until the thread sends it
  std::string incoming;            // the socket's thread only: the text of the event being delivered
};

#endif
