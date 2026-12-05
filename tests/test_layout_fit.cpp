#include "test_common.hpp"
#include "UI/Layout.hpp"
#include <cassert>
#include <cmath>
#include <vector>

static bool Near(F32 a, F32 b) { return std::fabs(a - b) < 0.01f; }

static FlexDimension Flex(F32 proportion, F32 size = 0, F32 min = 0, F32 max = LAYOUT_DIMENSION_MAX)
{
  return {proportion, 0, size, min, max};
}

static F32 Total(const std::vector<FlexDimension> &d)
{
  F32 t = 0;
  for (auto &x : d) t += x.size;
  return t;
}

void test_layout_fit_shares_by_proportion()
{
  std::vector<FlexDimension> d = {Flex(1), Flex(2), Flex(0, 30)};
  FitLayoutDimensions(d.data(), d.size(), 330);
  assert(Near(d[0].size, 100) && Near(d[1].size, 200) && Near(d[2].size, 30));
}

void test_layout_fit_max_hands_space_to_the_rest()
{
  std::vector<FlexDimension> d = {Flex(1, 0, 0, 100), Flex(1), Flex(1)};
  FitLayoutDimensions(d.data(), d.size(), 600);
  assert(Near(d[0].size, 100) && Near(d[1].size, 250) && Near(d[2].size, 250));
}

void test_layout_fit_clamps_after_redistributing()
{
  // The first round frees 100 from the first, which pushes the second past
  // its own max: it must be clamped too, the rest going to the third.
  std::vector<FlexDimension> d = {Flex(1, 0, 0, 100), Flex(1, 0, 0, 220), Flex(1)};
  FitLayoutDimensions(d.data(), d.size(), 600);
  assert(Near(d[0].size, 100) && Near(d[1].size, 220) && Near(d[2].size, 280));
  assert(Near(Total(d), 600));
}

void test_layout_fit_min_when_shrinking()
{
  std::vector<FlexDimension> d = {Flex(1, 0, 80), Flex(1, 0, 70), Flex(1)};
  FitLayoutDimensions(d.data(), d.size(), 150);
  assert(Near(d[0].size, 80) && Near(d[1].size, 70) && Near(d[2].size, 0));
}

void test_layout_fit_no_flex_keeps_sizes()
{
  std::vector<FlexDimension> d = {Flex(0, 40), Flex(0, 60)};
  FitLayoutDimensions(d.data(), d.size(), 500);
  assert(Near(d[0].size, 40) && Near(d[1].size, 60));
  assert(Near(CalculateAutoSize(d.data(), d.size()), 100));
  assert(Near(CalculateMaxSize(d.data(), d.size()), 60));
}

REGISTER_TEST(test_layout_fit_shares_by_proportion);
REGISTER_TEST(test_layout_fit_max_hands_space_to_the_rest);
REGISTER_TEST(test_layout_fit_clamps_after_redistributing);
REGISTER_TEST(test_layout_fit_min_when_shrinking);
REGISTER_TEST(test_layout_fit_no_flex_keeps_sizes);
