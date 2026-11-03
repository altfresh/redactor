#pragma once

// For something that isn't RefCnt'd (an Editor, a window) to let work it
// started find out later whether it's still there: it holds a Lifeline, hands
// out Watch()es, and they expire when the Lifeline is destroyed. A watch only
// tells; it never keeps the holder alive. Checking it races with the holder's
// destruction unless both happen on one thread (the main thread, normally).
//
// A copy or a move is a different holder (at a different address), so it gets
// a lifeline of its own: watches given out before still follow the original.

#include "RefCnt.hpp"

struct Lifeline
{
  struct Tag
  {
  };
  using Watch = WeakRef<Tag>;

  Lifeline() = default;
  Lifeline(const Lifeline &) {}
  Lifeline(Lifeline &&) noexcept {}
  Lifeline &operator=(const Lifeline &) { return *this; }
  Lifeline &operator=(Lifeline &&) noexcept { return *this; }

  // Expires with this Lifeline.
  auto Watching() const -> Watch { return Watch(this->tag); }

private:
  RefCnt<Tag> tag = RefCnt<Tag>::Make();
};
