#pragma once

#include "Basics/Types.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

enum class ViewportState
{
  IDLE,
  RUNNING,
  DEAD
};

struct ViewportClient
{
  ViewportState state = ViewportState::IDLE;

  // Process
  SDL_Process *process = nullptr;
  SDL_IOStream *stdin_stream = nullptr;
  SDL_IOStream *stdout_stream = nullptr;

  // Reader thread
  SDL_Thread *reader_thread = nullptr;
  std::atomic<bool> should_stop{false};
  std::atomic<bool> process_dead{false};

  // Frame buffer (mutex-protected, shared between reader thread and main thread)
  std::mutex frame_mutex;
  std::vector<U8> frame_pixels;
  int frame_w = 0;
  int frame_h = 0;
  bool frame_dirty = false;

  // Display texture
  SDL_Texture *texture = nullptr;
  int tex_w = 0;
  int tex_h = 0;

  // Current requested viewport size
  int viewport_w = 400;
  int viewport_h = 300;

  // Path to the game engine binary
  std::string engine_path;

  void Start(SDL_Renderer *renderer, const std::string &path, int w, int h);
  void Stop();
  bool PollFrame(SDL_Renderer *renderer);
  void SendResize(int w, int h);
  void SendMouseMotion(float dx, float dy, bool middle, bool right);
  void SendMouseWheel(float delta);
  void SendQuit();

  ~ViewportClient();

private:
  void SendJson(const std::string &json);
};
