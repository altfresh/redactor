#include "Services/WebSocketThread.hpp"

#if defined(REDACTOR_WEB_SOCKET)

#include "Doctor/Doctor.hpp"
#include <emscripten.h>
#include <emscripten/eventloop.h>
#include <emscripten/proxying.h>

EM_JS_DEPS(redactor_ws_deps, "$UTF8ToString,$stringToUTF8,$lengthBytesUTF8");

// These three run on the socket's thread, so the WebSocket is that worker's.
// Its sockets are kept by the address of their WebSocketThread.
EM_JS(void, RedactorWsOpen, (WebSocketThread *self, const char *url_ptr), {
  var url = UTF8ToString(url_ptr);
  var link = { ws: null, stopped: false, wait: 1000, timer: 0 };
  Module.redactorWs = Module.redactorWs || {};
  Module.redactorWs[self] = link;

  function report(event, text, code) {
    var size = 0;
    if (text) {
      // Copied into a buffer the thread owns, with the NUL stringToUTF8 adds.
      size = lengthBytesUTF8(text);
      stringToUTF8(text, _RedactorWsBuffer(self, size + 1), size + 1);
    }
    _RedactorWsEvent(self, event, size, code);
  }
  function retry() {
    link.timer = setTimeout(connect, link.wait);
    link.wait = Math.min(link.wait * 2, 5000);
  }
  function connect() {
    link.timer = 0;
    if (link.stopped) return;
    var ws;
    try {
      ws = new WebSocket(url);
    } catch (e) {
      report(3, String(e), 0);
      retry();
      return;
    }
    link.ws = ws;
    ws.onopen = function() {
      link.wait = 1000;
      report(0, null, 0);
    };
    ws.onmessage = function(e) {
      if (typeof e.data === "string") report(1, e.data, 0);
    };
    ws.onerror = function() {
      report(3, "WebSocket error", 0);
    };
    ws.onclose = function(e) {
      if (link.ws !== ws) return;
      link.ws = null;
      report(2, e.reason || "", e.code);
      if (!link.stopped && e.code !== 4001) retry();
    };
  }
  connect();
});

EM_JS(int, RedactorWsSend, (WebSocketThread *self, const char *text), {
  var link = Module.redactorWs && Module.redactorWs[self];
  if (!link || !link.ws || link.ws.readyState !== 1) return 0;
  link.ws.send(UTF8ToString(text));
  return 1;
});

EM_JS(void, RedactorWsClose, (WebSocketThread *self), {
  var link = Module.redactorWs && Module.redactorWs[self];
  if (!link) return;
  link.stopped = true;
  if (link.timer) clearTimeout(link.timer);
  var ws = link.ws;
  link.ws = null;
  if (ws) {
    ws.onopen = ws.onmessage = ws.onerror = ws.onclose = null;
    ws.close();
  }
  delete Module.redactorWs[self];
});

// Room for the text of the next event, which the JavaScript above copies in.
extern "C" EMSCRIPTEN_KEEPALIVE char *RedactorWsBuffer(WebSocketThread *self, int size)
{
  self->incoming.resize((size_t)size);
  return self->incoming.data();
}

extern "C" EMSCRIPTEN_KEEPALIVE void RedactorWsEvent(WebSocketThread *self, int event, int text_size, int code)
{
  if (!self->on_event) return;
  self->on_event((WebSocketThread::Event)event, std::string_view(self->incoming.data(), (size_t)text_size), code);
}

static void *WebSocketThreadMain(void *arg)
{
  WebSocketThread *self = (WebSocketThread *)arg;
  RedactorWsOpen(self, self->url.c_str());
  // Returns to the worker's event loop, where the socket's events and the
  // work proxied below arrive, until Stop.
  emscripten_exit_with_live_runtime();
  return nullptr;
}

static void WebSocketThreadFlush(void *arg)
{
  WebSocketThread *self = (WebSocketThread *)arg;
  std::vector<std::string> batch;
  {
    std::lock_guard<std::mutex> lock(self->outbox_mtx);
    batch.swap(self->outbox);
  }
  for (const std::string &text : batch) RedactorWsSend(self, text.c_str());
}

static void WebSocketThreadStop(void *arg)
{
  RedactorWsClose((WebSocketThread *)arg);
  // Undoes emscripten_exit_with_live_runtime: the thread ends once this returns.
  emscripten_runtime_keepalive_pop();
}

bool WebSocketThread::Start(std::string url_in, EventFn fn)
{
  Stop();
  this->url = std::move(url_in);
  this->on_event = std::move(fn);

  // Emscripten's default thread stack is 64 KB; the events parse JSON and run
  // RemoteClient's callbacks.
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 1 << 20);
  int rc = pthread_create(&this->thread, &attr, WebSocketThreadMain, this);
  pthread_attr_destroy(&attr);
  if (rc != 0) {
    Doctor::LogError("WebSocketThread: can't start a thread (%d)", rc);
    return false;
  }
  this->started = true;
  return true;
}

void WebSocketThread::SendText(std::string text)
{
  if (!this->started) return;
  {
    std::lock_guard<std::mutex> lock(this->outbox_mtx);
    this->outbox.push_back(std::move(text));
  }
  emscripten_proxy_async(emscripten_proxy_get_system_queue(), this->thread, WebSocketThreadFlush, this);
}

void WebSocketThread::Stop()
{
  if (!this->started) return;
  this->started = false;
  // Queued behind every flush, so what was sent before goes out first.
  emscripten_proxy_async(emscripten_proxy_get_system_queue(), this->thread, WebSocketThreadStop, this);
  pthread_join(this->thread, nullptr);
  std::lock_guard<std::mutex> lock(this->outbox_mtx);
  this->outbox.clear();
}

#endif
