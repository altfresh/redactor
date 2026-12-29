#pragma once
#include <string>
#include <vector>

struct Body
{
  double x, y, vx, vy;
  char glyph;
};

struct World
{
  std::vector<Body> bodies;
  int tick = 0; // never reset: if it goes back to 0, the program was restarted

  World();
  void Step();
  std::string Draw() const;
  std::string Status() const;
};
