# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "/home/matej/redactor/build-native/_deps/uvwasi-src")
  file(MAKE_DIRECTORY "/home/matej/redactor/build-native/_deps/uvwasi-src")
endif()
file(MAKE_DIRECTORY
  "/home/matej/redactor/build-native/_deps/uvwasi-build"
  "/home/matej/redactor/build-native/_deps/uvwasi-subbuild/uvwasi-populate-prefix"
  "/home/matej/redactor/build-native/_deps/uvwasi-subbuild/uvwasi-populate-prefix/tmp"
  "/home/matej/redactor/build-native/_deps/uvwasi-subbuild/uvwasi-populate-prefix/src/uvwasi-populate-stamp"
  "/home/matej/redactor/build-native/_deps/uvwasi-subbuild/uvwasi-populate-prefix/src"
  "/home/matej/redactor/build-native/_deps/uvwasi-subbuild/uvwasi-populate-prefix/src/uvwasi-populate-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/home/matej/redactor/build-native/_deps/uvwasi-subbuild/uvwasi-populate-prefix/src/uvwasi-populate-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/home/matej/redactor/build-native/_deps/uvwasi-subbuild/uvwasi-populate-prefix/src/uvwasi-populate-stamp${cfgdir}") # cfgdir has leading slash
endif()
