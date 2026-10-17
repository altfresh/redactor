#include "test_common.hpp"
#include "Basics/Paths.hpp"
#include <cassert>
#include <string>

// The accessory bar itself is tested on the real window, in
// test_app_window.cpp (test_app_accessory_bar_latches_modifier_once).

void test_android_and_base_asset_resolution()
{
  std::string resolved = Paths::Resource("assets/icons2.png");
  assert(!resolved.empty());
  assert(resolved.find("assets/icons2.png") != std::string::npos);
}
REGISTER_TEST(test_android_and_base_asset_resolution);
