#include "world.hpp"

#include <algorithm>
#include <cmath>

static int bounces = 0;

World::World()
{
  for (int i = 0; i < 5; i++) bodies.push_back({8.0 + i * 9, 2.0 + i, 1.0 - i * 0.4, 0.5, char('a' + i)});
}

static double Gravity(const Body &body)
{
  return 0.0;
}

void World::Step()
{
  tick++;
  for (Body &body : bodies) {
    body.vy += Gravity(body);
    body.x += body.vx;
    body.y += body.vy;
    if (body.x < 0 || body.x > 59) { body.vx = -body.vx; bounces++; }
    if (body.y < 0 || body.y > 9) { body.vy = -body.vy; bounces++; }
    body.x = std::clamp(body.x, 0.0, 59.0);
    body.y = std::clamp(body.y, 0.0, 9.0);
  }
}

std::string World::Draw() const
{
  std::vector<std::string> rows(10, std::string(60, ' '));
  for (const Body &body : bodies) {
    rows[(size_t)std::lround(body.y)][(size_t)std::lround(body.x)] = body.glyph;
  }
  std::string all;
  for (const std::string &row : rows) all += row + "\n";
  return all;
}

std::string World::Status() const
{
  return "tick " + std::to_string(tick) + "  bounces " + std::to_string(bounces);
}
