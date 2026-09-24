#include "ViewportClient.hpp"
#include "Doctor/Doctor.hpp"
#include <cstring>

struct ViewportReaderCtx
{
  SDL_IOStream *stdout_stream;
  std::atomic<bool> *should_stop;
  std::atomic<bool> *process_dead;
  std::mutex *frame_mutex;
  std::vector<U8> *frame_pixels;
  int *frame_w;
  int *frame_h;
  bool *frame_dirty;
};

static int SDLCALL ViewportReaderThread(void *data)
{
  ViewportReaderCtx *ctx = (ViewportReaderCtx *)data;

  // Read binary frames: [u32 width][u32 height][u32 size][RGBA pixels...]
  while (!ctx->should_stop->load())
  {
    // Read 12-byte header
    U8 header_buf[12];
    size_t header_read = 0;
    while (header_read < 12 && !ctx->should_stop->load())
    {
      size_t n = SDL_ReadIO(ctx->stdout_stream, header_buf + header_read,
                            12 - header_read);
      if (n == 0)
      {
        auto status = SDL_GetIOStatus(ctx->stdout_stream);
        if (status == SDL_IO_STATUS_ERROR || status == SDL_IO_STATUS_EOF)
        {
          ctx->process_dead->store(true);
          delete ctx;
          return 0;
        }
        SDL_Delay(1);
        continue;
      }
      header_read += n;
    }

    if (ctx->should_stop->load())
      break;

    uint32_t w, h, size;
    memcpy(&w, header_buf, 4);
    memcpy(&h, header_buf + 4, 4);
    memcpy(&size, header_buf + 8, 4);

    if (w == 0 || h == 0 || size == 0 || size != w * h * 4)
    {
      Doctor::LogError("ViewportClient: invalid frame header: %ux%u size=%u",
                       w, h, size);
      continue;
    }

    // Read pixel data
    std::vector<U8> pixels(size);
    size_t pixels_read = 0;
    while (pixels_read < size && !ctx->should_stop->load())
    {
      size_t n = SDL_ReadIO(ctx->stdout_stream, pixels.data() + pixels_read,
                            size - pixels_read);
      if (n == 0)
      {
        auto status = SDL_GetIOStatus(ctx->stdout_stream);
        if (status == SDL_IO_STATUS_ERROR || status == SDL_IO_STATUS_EOF)
        {
          ctx->process_dead->store(true);
          delete ctx;
          return 0;
        }
        SDL_Delay(1);
        continue;
      }
      pixels_read += n;
    }

    if (ctx->should_stop->load())
      break;

    // Store the latest frame
    {
      std::lock_guard<std::mutex> lock(*ctx->frame_mutex);
      *ctx->frame_pixels = std::move(pixels);
      *ctx->frame_w = (int)w;
      *ctx->frame_h = (int)h;
      *ctx->frame_dirty = true;
    }
  }

  delete ctx;
  return 0;
}

void ViewportClient::Start(SDL_Renderer *renderer, const std::string &path,
                           int w, int h)
{
  if (state == ViewportState::RUNNING)
    return;

  engine_path = path;
  viewport_w = w;
  viewport_h = h;
  process_dead.store(false);

  // Build args
  std::string w_str = std::to_string(w);
  std::string h_str = std::to_string(h);
  const char *args[] = {path.c_str(),     "--viewport-server", "--width",
                        w_str.c_str(), "--height",          h_str.c_str(),
                        nullptr};

  SDL_PropertiesID propid = SDL_CreateProperties();
  SDL_SetPointerProperty(propid, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                         (void *)args);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,
                        SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER,
                        SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER,
                        SDL_PROCESS_STDIO_INHERITED);

  process = SDL_CreateProcessWithProperties(propid);
  SDL_DestroyProperties(propid);

  if (!process)
  {
    Doctor::LogError("ViewportClient: Failed to start viewport server: %s",
                     SDL_GetError());
    state = ViewportState::DEAD;
    return;
  }

  stdin_stream = SDL_GetProcessInput(process);
  stdout_stream = SDL_GetProcessOutput(process);

  if (!stdin_stream || !stdout_stream)
  {
    Doctor::LogError("ViewportClient: Failed to get process IO streams");
    SDL_KillProcess(process, true);
    SDL_DestroyProcess(process);
    process = nullptr;
    state = ViewportState::DEAD;
    return;
  }

  state = ViewportState::RUNNING;
  should_stop.store(false);

  auto *ctx = new ViewportReaderCtx{
      .stdout_stream = stdout_stream,
      .should_stop = &should_stop,
      .process_dead = &process_dead,
      .frame_mutex = &frame_mutex,
      .frame_pixels = &frame_pixels,
      .frame_w = &frame_w,
      .frame_h = &frame_h,
      .frame_dirty = &frame_dirty,
  };

  reader_thread =
      SDL_CreateThread(ViewportReaderThread, "ViewportReader", ctx);
  if (!reader_thread)
  {
    delete ctx;
    Stop();
    return;
  }

  Doctor::LogInfo("ViewportClient: Started viewport server: %s", path.c_str());
}

void ViewportClient::Stop()
{
  if (state == ViewportState::IDLE)
    return;

  should_stop.store(true);

  if (process && stdin_stream && state == ViewportState::RUNNING)
  {
    SendJson("{\"cmd\":\"quit\"}\n");
  }

  if (process)
  {
    SDL_KillProcess(process, true);
  }

  if (reader_thread)
  {
    SDL_WaitThread(reader_thread, nullptr);
    reader_thread = nullptr;
  }

  if (process)
  {
    SDL_DestroyProcess(process);
    process = nullptr;
  }

  stdin_stream = nullptr;
  stdout_stream = nullptr;

  if (texture)
  {
    SDL_DestroyTexture(texture);
    texture = nullptr;
  }

  tex_w = 0;
  tex_h = 0;
  state = ViewportState::IDLE;
}

bool ViewportClient::PollFrame(SDL_Renderer *renderer)
{
  // Check if process died
  if (process_dead.load() && state == ViewportState::RUNNING)
  {
    state = ViewportState::DEAD;
  }

  std::lock_guard<std::mutex> lock(frame_mutex);
  if (!frame_dirty)
    return false;

  frame_dirty = false;

  // Recreate texture if dimensions changed
  if (frame_w != tex_w || frame_h != tex_h)
  {
    if (texture)
    {
      SDL_DestroyTexture(texture);
    }
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                SDL_TEXTUREACCESS_STREAMING, frame_w, frame_h);
    tex_w = frame_w;
    tex_h = frame_h;
  }

  if (texture && !frame_pixels.empty())
  {
    SDL_UpdateTexture(texture, nullptr, frame_pixels.data(), frame_w * 4);
  }

  return true;
}

void ViewportClient::SendResize(int w, int h)
{
  if (state != ViewportState::RUNNING)
    return;
  viewport_w = w;
  viewport_h = h;
  char buf[128];
  snprintf(buf, sizeof(buf), "{\"cmd\":\"resize\",\"w\":%d,\"h\":%d}\n", w, h);
  SendJson(buf);
}

void ViewportClient::SendMouseMotion(float dx, float dy, bool middle,
                                     bool right)
{
  if (state != ViewportState::RUNNING)
    return;
  char buf[256];
  snprintf(buf, sizeof(buf),
           "{\"cmd\":\"mouse_motion\",\"dx\":%.2f,\"dy\":%.2f,\"middle\":%s,"
           "\"right\":%s}\n",
           dx, dy, middle ? "true" : "false", right ? "true" : "false");
  SendJson(buf);
}

void ViewportClient::SendMouseWheel(float delta)
{
  if (state != ViewportState::RUNNING)
    return;
  char buf[128];
  snprintf(buf, sizeof(buf), "{\"cmd\":\"mouse_wheel\",\"delta\":%.2f}\n",
           delta);
  SendJson(buf);
}

void ViewportClient::SendQuit()
{
  if (state != ViewportState::RUNNING)
    return;
  SendJson("{\"cmd\":\"quit\"}\n");
}

void ViewportClient::SendJson(const std::string &json)
{
  if (!stdin_stream)
    return;
  size_t written = 0;
  while (written < json.size())
  {
    size_t n =
        SDL_WriteIO(stdin_stream, json.data() + written, json.size() - written);
    if (n == 0)
      break;
    written += n;
  }
  SDL_FlushIO(stdin_stream);
}

ViewportClient::~ViewportClient()
{
  Stop();
}
