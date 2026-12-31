# A program to edit while it runs: see docs/dev/live.md.
cmake_minimum_required(VERSION 3.20)
project(live_demo CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_executable(orbit main.cpp world.cpp)
