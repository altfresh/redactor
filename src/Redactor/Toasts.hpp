#pragma once

#include "Basics/Types.hpp"
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

// Short messages that appear over the window for a few seconds without taking
// focus. The queue holds no clock: callers pass the time (milliseconds), so
// it can be tested without a window.
struct Toast
{
  enum class Level { INFO, WARN, FAILED };

  U64 id = 0;
  std::string text;
  Level level = Level::INFO;
  U64 expires_at = 0;
  U64 duration = 0;
  // Runs when the toast is clicked (which also dismisses it).
  std::function<void()> on_click;
};

struct ToastQueue
{
  static constexpr size_t MAX_VISIBLE = 5;
  static constexpr U64 DEFAULT_MS = 5000;
  static constexpr U64 FAILED_MS = 10000;

  std::vector<Toast> toasts; // oldest first
  U64 next_id = 1;

  // The same text again refreshes the toast already showing (and takes the new
  // click action) rather than stacking a copy. Past MAX_VISIBLE the oldest goes.
  auto Show(U64 now, std::string text, Toast::Level level = Toast::Level::INFO,
            std::function<void()> on_click = {}, U64 duration = 0) -> U64
  {
    if (duration == 0) duration = level == Toast::Level::FAILED ? FAILED_MS : DEFAULT_MS;
    for (Toast &toast : this->toasts) {
      if (toast.text == text) {
        toast.level = level;
        toast.duration = duration;
        toast.expires_at = now + duration;
        toast.on_click = std::move(on_click);
        return toast.id;
      }
    }
    if (this->toasts.size() >= MAX_VISIBLE) this->toasts.erase(this->toasts.begin());
    this->toasts.push_back({this->next_id++, std::move(text), level, now + duration, duration, std::move(on_click)});
    return this->toasts.back().id;
  }

  // Drops the ones whose time is up. `hovered_id`: a toast the mouse is over
  // doesn't run out (its time starts again).
  auto Expire(U64 now, U64 hovered_id = 0) -> void
  {
    for (Toast &toast : this->toasts) {
      if (toast.id == hovered_id) toast.expires_at = now + toast.duration;
    }
    this->toasts.erase(std::remove_if(this->toasts.begin(), this->toasts.end(),
                                      [now](const Toast &toast) { return toast.expires_at <= now; }),
                       this->toasts.end());
  }

  auto Dismiss(U64 id) -> void
  {
    this->toasts.erase(std::remove_if(this->toasts.begin(), this->toasts.end(),
                                      [id](const Toast &toast) { return toast.id == id; }),
                       this->toasts.end());
  }
};
