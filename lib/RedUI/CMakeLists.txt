cmake_minimum_required(VERSION 3.29.2)

project(RedUI)

set(CMAKE_CXX_STANDARD 20)

find_package(SDL3 REQUIRED CONFIG)
find_package(SDL3_ttf REQUIRED CONFIG)
find_package(SDL3_image REQUIRED CONFIG)

add_library(RedUI STATIC
  Basics/Types.hpp
  Basics/Math.hpp
  Basics/StrBuf.hpp
  Basics/StrBuf.cpp
  Basics/Mem.hpp
  Basics/Fnv64.hpp
  UI/Builder.hpp
  UI/Builder.cpp
  UI/Layout.hpp
  UI/Layout.cpp
  UI/Focus.hpp
  UI/Focus.cpp
  Gfx/ResourcePack.hpp
  Gfx/ResourcePack.cpp
  Gfx/ScreenCache.hpp
  Gfx/ScreenCache.cpp
  Gfx/Graphics.hpp
  Gfx/Graphics.cpp
  Components/Button.hpp
  Components/Button.cpp
  Components/Popup.hpp
  Components/Popup.cpp
  Components/TabView.hpp
  Components/TabView.cpp
  Components/ContextMenu.hpp
  Components/ContextMenu.cpp
  Components/ActionMenu.hpp
  Components/ActionMenu.cpp
  Components/StatusBar.hpp
  Components/StatusBar.cpp
)

target_include_directories(RedUI PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(RedUI PUBLIC
  SDL3::SDL3 SDL3_ttf::SDL3_ttf SDL3_image::SDL3_image
)
