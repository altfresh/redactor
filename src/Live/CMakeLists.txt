# redactor-live (see docs/dev/live.md). Part of Redactor's build, and also a project of
# its own, to build without the rest: cmake -S src/Live -B <dir>.
cmake_minimum_required(VERSION 3.20)
project(redactor_live C CXX)

set(LIVE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(CMAKE_CXX_STANDARD 20)
# No modules here to scan for, and clang-scan-deps may not be installed.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/live")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/live") # redactor-live finds the agent next to itself

find_program(REDACTOR_LLVM_CONFIG NAMES llvm-config-23 llvm-config)
if(REDACTOR_LLVM_CONFIG)
  execute_process(COMMAND ${REDACTOR_LLVM_CONFIG} --includedir OUTPUT_VARIABLE LIVE_LLVM_INCLUDE OUTPUT_STRIP_TRAILING_WHITESPACE)
  execute_process(COMMAND ${REDACTOR_LLVM_CONFIG} --libdir OUTPUT_VARIABLE LIVE_LLVM_LIB OUTPUT_STRIP_TRAILING_WHITESPACE)
  execute_process(COMMAND ${REDACTOR_LLVM_CONFIG} --version OUTPUT_VARIABLE LIVE_LLVM_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE)
  string(REGEX MATCH "^[0-9]+" LIVE_LLVM_MAJOR "${LIVE_LLVM_VERSION}")
  find_library(REDACTOR_CLANG_CPP NAMES clang-cpp libclang-cpp.so.${LIVE_LLVM_MAJOR} libclang-cpp.so.${LIVE_LLVM_MAJOR}.1 HINTS ${LIVE_LLVM_LIB})
  find_library(REDACTOR_LLVM_SO NAMES LLVM-${LIVE_LLVM_MAJOR} LLVM HINTS ${LIVE_LLVM_LIB})
endif()
# Only the version it's written against: clang's C++ API changes with each.
if(NOT REDACTOR_CLANG_CPP OR NOT REDACTOR_LLVM_SO OR NOT LIVE_LLVM_MAJOR EQUAL 23 OR NOT EXISTS "${LIVE_LLVM_INCLUDE}/clang/AST/AST.h")
  if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(FATAL_ERROR "redactor-live needs clang 23's development files (Debian/Ubuntu: libclang-23-dev)")
  endif()
  message(STATUS "redactor-live: off (needs clang 23's development files)")
  return()
endif()

if(NOT TARGET cJSON)
  add_library(cJSON STATIC ${LIVE_ROOT}/vendored/cJSON/cJSON.c)
endif()
set(LIVE_WARNINGS -Wall -Wextra -Wpedantic -Wshadow)

add_library(redactor_live_agent SHARED LiveAgent.cpp)
target_include_directories(redactor_live_agent PRIVATE ${LIVE_ROOT}/src)
target_compile_options(redactor_live_agent PRIVATE ${LIVE_WARNINGS} -fno-exceptions -fno-rtti)

add_library(redactor_live_core STATIC
  LiveCompare.cpp LiveCompiler.cpp LiveEngine.cpp LiveLinker.cpp LiveSource.cpp ${LIVE_ROOT}/src/Basics/FS.cpp)
target_include_directories(redactor_live_core PUBLIC ${LIVE_ROOT}/src)
target_include_directories(redactor_live_core SYSTEM PUBLIC ${LIVE_ROOT}/vendored/cJSON ${LIVE_LLVM_INCLUDE})
target_compile_options(redactor_live_core PRIVATE ${LIVE_WARNINGS})
target_link_libraries(redactor_live_core PUBLIC ${REDACTOR_CLANG_CPP} ${REDACTOR_LLVM_SO})

add_executable(redactor-live Boot_RedactorLive.cpp)
target_compile_options(redactor-live PRIVATE ${LIVE_WARNINGS})
target_link_libraries(redactor-live PRIVATE redactor_live_core cJSON)
# With all of clang's types in its debug info, g++ takes over 2 GB for this file.
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/LiveCompiler.cpp PROPERTIES COMPILE_OPTIONS "-g1;-Wno-nonnull") # clang's headers set that one off

add_dependencies(redactor-live redactor_live_agent)

add_executable(live_source_test ${LIVE_ROOT}/tests/live/live_source_test.cpp)
target_link_libraries(live_source_test PRIVATE redactor_live_core)
