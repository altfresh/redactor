#pragma once
#include "UI/Builder.hpp"

struct Redactor;
struct RedactorWindow;

struct HomeView {
  void Draw(Redactor &redactor, UiBuilder &ui);
  void Draw(RedactorWindow &window, UiBuilder &ui);
};
