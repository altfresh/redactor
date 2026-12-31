cmake_minimum_required(VERSION 3.30)
set(CMAKE_POLICY_VERSION_MINIMUM 3.10 CACHE STRING "Minimum policy version for subprojects")
set(CMAKE_WARN_DEPRECATED OFF CACHE BOOL "" FORCE)
project(redactor VERSION 1.0.0)

# Faster local builds when the tools are installed; nothing changes when
# they aren't. Pass -DCMAKE_<LANG>_COMPILER_LAUNCHER= / -DCMAKE_LINKER_TYPE=
# to override.
find_program(REDACTOR_CCACHE ccache)
if(REDACTOR_CCACHE AND NOT EMSCRIPTEN)
  if(NOT DEFINED CMAKE_C_COMPILER_LAUNCHER)
    set(CMAKE_C_COMPILER_LAUNCHER "${REDACTOR_CCACHE}")
  endif()
  if(NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${REDACTOR_CCACHE}")
  endif()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID AND NOT DEFINED CMAKE_LINKER_TYPE)
  find_program(REDACTOR_MOLD mold)
  if(REDACTOR_MOLD)
    set(CMAKE_LINKER_TYPE MOLD)
  endif()
endif()

# Default to an optimized build with debug info when no build type/generator
# config was specified, so a plain `cmake .. && cmake --build .` produces
# meaningful performance numbers instead of an unoptimized -O0 binary.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Build type" FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
    "Debug" "Release" "RelWithDebInfo" "MinSizeRel")
endif()

function (x_copy_file P_SRC P_DST)
  add_custom_command(
    TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy "${P_SRC}" "${P_DST}"
    VERBATIM
  )
endfunction()

function (x_copy_dir P_SRC P_DST)
  add_custom_command(
    TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${P_SRC}" "${P_DST}"
    VERBATIM
  )
endfunction()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS 1)

# Applied only to redactor's own targets (below), not the vendored
# third-party sources built via add_subdirectory/FetchContent above and
# below this point — we don't control those and don't want their warning
# noise. MSVC doesn't understand GCC/Clang spellings, so skip it there
# rather than have it silently ignore each flag with a D9002 warning.
if(NOT MSVC)
  set(REDACTOR_WARNING_FLAGS -Wall -Wextra -Wpedantic -Wshadow)
else()
  set(REDACTOR_WARNING_FLAGS)
endif()

if(WIN32)
  add_compile_definitions(NOMINMAX)
endif()

if(EMSCRIPTEN)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries for Emscripten" FORCE)
endif()

# The web build with threads. It is the one that can connect to `redactor
# --serve` (--connect): the socket needs a thread of its own, see
# src/Services/WebSocketThread.hpp. Its page only runs cross-origin isolated
# (COOP and COEP headers, see scripts/serve_web.py), which plain static hosting
# can't do, so the default build stays without threads.
option(REDACTOR_WEB_THREADS "Web build with threads, to connect to redactor --serve" OFF)
if(EMSCRIPTEN AND REDACTOR_WEB_THREADS)
  add_compile_options(-pthread)
  # A thread started and joined before the page gets back to its event loop
  # needs a worker that already exists. The default thread stack is 64 KB.
  add_link_options(-pthread -sPTHREAD_POOL_SIZE=8 -sDEFAULT_PTHREAD_STACK_SIZE=1MB)
endif()

option(REDACTOR_USE_ASAN "Enable Address and Undefined Behavior Sanitizers" OFF)

if(REDACTOR_USE_ASAN)
  add_compile_options(-fsanitize=address,undefined -g -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# The Emscripten build needs a small fix to wasm3 (misc/*.patch).
# Editing the submodules would leave them permanently dirty and only work on
# the machine that did it, so patch a copy under the build tree instead and
# add that. Sets ${name_upper}_DIR to wherever the sources ended up.
function(redactor_add_patched_subdirectory name patch_file)
  string(TOUPPER "${name}" name_upper)
  set(src "${CMAKE_SOURCE_DIR}/vendored/${name}")
  set(copy_root "${CMAKE_BINARY_DIR}/_deps/patched")
  set(dst "${copy_root}/${name}")

  # Re-copy only when the submodule commit or the patch changed, so ordinary
  # reconfigures don't touch file timestamps and force a rebuild.
  execute_process(COMMAND git -C "${src}" rev-parse HEAD
    OUTPUT_VARIABLE src_rev OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  file(SHA256 "${patch_file}" patch_hash)
  set(want "${src_rev} ${patch_hash}")
  set(stamp "${dst}/.redactor-patch-stamp")
  set(have "")
  if(EXISTS "${stamp}")
    file(READ "${stamp}" have)
  endif()

  if(NOT have STREQUAL want)
    file(REMOVE_RECURSE "${dst}")
    file(COPY "${src}" DESTINATION "${copy_root}" PATTERN ".git" EXCLUDE)
    # dst has no .git of its own (excluded above), so without this, `git
    # apply` walks up and finds the *outer* redactor repo as its context —
    # and since dst's path there doesn't line up with the patch's a/b
    # headers, it silently "Skipped patch" (exit 0, file untouched) rather
    # than erroring, which the rc-check below can't catch. A throwaway
    # local repo makes dst its own unambiguous apply target.
    execute_process(COMMAND git init -q WORKING_DIRECTORY "${dst}")
    execute_process(COMMAND git apply --whitespace=nowarn "${patch_file}"
      WORKING_DIRECTORY "${dst}" RESULT_VARIABLE rc ERROR_VARIABLE err)
    file(REMOVE_RECURSE "${dst}/.git")
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR "Applying ${patch_file} to a copy of vendored/${name} failed "
        "(is the submodule modified, or at a different commit?):\n${err}")
    endif()
    file(WRITE "${stamp}" "${want}")
  endif()

  add_subdirectory("${dst}" "${CMAKE_BINARY_DIR}/vendored/${name}" EXCLUDE_FROM_ALL)
  set(${name_upper}_DIR "${dst}" PARENT_SCOPE)
endfunction()

set(WASM3_DIR "${CMAKE_SOURCE_DIR}/vendored/wasm3")
if(EMSCRIPTEN)
  redactor_add_patched_subdirectory(wasm3 "${CMAKE_SOURCE_DIR}/misc/wasm3_emscripten_fix.patch")
else()
  add_subdirectory(vendored/wasm3 EXCLUDE_FROM_ALL)
endif()

if(NOT EMSCRIPTEN)
  include(FetchContent)
  FetchContent_Declare(
    ixwebsocket
    GIT_REPOSITORY https://github.com/machinezone/IXWebSocket.git
    GIT_TAG v11.4.4
    # From a clean checkout, so a build dir patched before re-applies them all.
    PATCH_COMMAND git checkout -- .
      COMMAND git apply --whitespace=fix "${CMAKE_SOURCE_DIR}/cmake/patches/ixwebsocket-echo-subprotocol.patch"
                                         "${CMAKE_SOURCE_DIR}/cmake/patches/ixwebsocket-server-close-once.patch"
    UPDATE_DISCONNECTED 1
  )
  set(USE_TLS OFF CACHE BOOL "" FORCE)
  set(USE_WS_TEST OFF CACHE BOOL "" FORCE)
  set(USE_ZLIB OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(ixwebsocket)
if(TARGET ixwebsocket)
  # Vendored upstream code: its unused-parameter warnings are not ours to fix.
  target_compile_options(ixwebsocket PRIVATE -Wno-unused-parameter)
endif()
endif()

# SDL3, SDL3_ttf, SDL3_image: use Emscripten ports or system/vendored packages
if(EMSCRIPTEN)
  # Use Emscripten ports for SDL3 and SDL3_ttf.
  # SDL3_image has no Emscripten port; use SDL3 built-in image loading.
  add_compile_options(-sUSE_SDL=3 -sUSE_SDL_TTF=3)
  add_link_options(-sUSE_SDL=3 -sUSE_SDL_TTF=3)
else()
  # SDL3, SDL3_ttf, SDL3_image: use system packages or fallback to vendored
  find_package(SDL3 CONFIG)
  find_package(SDL3_ttf CONFIG)
  find_package(SDL3_image CONFIG)

  # Android loads SDL3, SDL3_ttf and SDL3_image as shared libraries
  # (RedactorActivity.getLibraries). IXWebSocket sets BUILD_SHARED_LIBS OFF
  # earlier, which would otherwise carry over into the SDL builds.
  if(ANDROID)
    set(REDACTOR_SAVED_BUILD_SHARED_LIBS "${BUILD_SHARED_LIBS}")
    set(BUILD_SHARED_LIBS ON)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
  endif()

  if(NOT SDL3_FOUND)
    add_subdirectory(vendored/SDL EXCLUDE_FROM_ALL)
  endif()
  if(NOT SDL3_ttf_FOUND)
    set(SDLTTF_VENDORED ON CACHE BOOL "" FORCE)
    add_subdirectory(vendored/SDL_ttf EXCLUDE_FROM_ALL)
  endif()
  if(NOT SDL3_image_FOUND)
    set(SDLIMAGE_VENDORED ON CACHE BOOL "" FORCE)
    set(SDLIMAGE_AVIF OFF CACHE BOOL "" FORCE)
    set(SDLIMAGE_BMP OFF CACHE BOOL "" FORCE)
    set(SDLIMAGE_JPEG OFF CACHE BOOL "" FORCE)
    set(SDLIMAGE_WEBP OFF CACHE BOOL "" FORCE)
    add_subdirectory(vendored/SDL_image EXCLUDE_FROM_ALL)
  endif()
  if(ANDROID)
    set(BUILD_SHARED_LIBS "${REDACTOR_SAVED_BUILD_SHARED_LIBS}")
  endif()
endif()

add_library(cJSON STATIC
  vendored/cJSON/cJSON.c)

add_library(tree-sitter STATIC
  vendored/tree-sitter/lib/src/lib.c)
target_include_directories(tree-sitter PRIVATE
  vendored/tree-sitter/lib/include
  vendored/tree-sitter/lib/src)

# Umka (https://github.com/vtereshkov/umka-lang) ships no CMake build of
# its own, so — like the tree-sitter grammars below — its sources are
# built directly here. src/umka.c (the standalone CLI's main()) is
# intentionally excluded: Redactor embeds the interpreter/compiler itself
# via umka_api.h (see src/Ext/UmkaRunner.cpp and src/Ext/UmkaHostApi.cpp).
add_library(umka STATIC
  vendored/umka/src/umka_api.c
  vendored/umka/src/umka_common.c
  vendored/umka/src/umka_compiler.c
  vendored/umka/src/umka_const.c
  vendored/umka/src/umka_decl.c
  vendored/umka/src/umka_expr.c
  vendored/umka/src/umka_gen.c
  vendored/umka/src/umka_ident.c
  vendored/umka/src/umka_lexer.c
  vendored/umka/src/umka_runtime.c
  vendored/umka/src/umka_stmt.c
  vendored/umka/src/umka_types.c
  vendored/umka/src/umka_vm.c)
target_include_directories(umka PRIVATE vendored/umka/src)
# Avoids dllexport/dllimport decorations — the interpreter is linked
# straight into Redactor rather than built as a shared library. PUBLIC so
# it also applies when Ext/UmkaRunner.hpp includes umka_api.h elsewhere.
target_compile_definitions(umka PUBLIC UMKA_STATIC)
if(UNIX)
  target_link_libraries(umka PRIVATE m)
endif()
if(UNIX AND NOT APPLE)
  target_link_libraries(umka PRIVATE dl)
endif()

# The standalone `umka` command (the interpreter's own main(), built from the
# same sources as the embedded one), next to the redactor binary. The lesson
# extension runs a learner's program with it, so nothing has to be installed
# first; `tasks::spawn("@umka", ...)` finds it. There are no processes to run
# it in on the web or Android.
if(NOT EMSCRIPTEN AND NOT ANDROID)
  add_executable(umka-cli vendored/umka/src/umka.c)
  set_target_properties(umka-cli PROPERTIES OUTPUT_NAME umka)
  target_include_directories(umka-cli PRIVATE vendored/umka/src)
  target_link_libraries(umka-cli PRIVATE umka)
endif()

add_library(lua STATIC
  vendored/lua/lapi.c
  vendored/lua/lauxlib.c
  vendored/lua/lbaselib.c
  vendored/lua/lcode.c
  vendored/lua/lcorolib.c
  vendored/lua/lctype.c
  vendored/lua/ldblib.c
  vendored/lua/ldebug.c
  vendored/lua/ldo.c
  vendored/lua/ldump.c
  vendored/lua/lfunc.c
  vendored/lua/lgc.c
  vendored/lua/linit.c
  vendored/lua/liolib.c
  vendored/lua/llex.c
  vendored/lua/lmathlib.c
  vendored/lua/lmem.c
  vendored/lua/loadlib.c
  vendored/lua/lobject.c
  vendored/lua/lopcodes.c
  vendored/lua/loslib.c
  vendored/lua/lparser.c
  vendored/lua/lstate.c
  vendored/lua/lstring.c
  vendored/lua/lstrlib.c
  vendored/lua/ltable.c
  vendored/lua/ltablib.c
  vendored/lua/ltm.c
  vendored/lua/lundump.c
  vendored/lua/lutf8lib.c
  vendored/lua/lvm.c
  vendored/lua/lzio.c)
target_include_directories(lua PUBLIC vendored/lua)
if(UNIX)
  target_link_libraries(lua PRIVATE m)
endif()
if(UNIX AND NOT APPLE)
  target_link_libraries(lua PRIVATE dl)
endif()

# The QuickJS engine (vendored/quickjs, see its README): the JavaScript plugin
# runner and the find bar's regex engine. It doesn't build on Windows, so it's
# off there by default; without it, JavaScript plugins fail to load and regex
# search reports that it's unavailable.
if(WIN32)
  set(REDACTOR_QUICKJS_DEFAULT OFF)
else()
  set(REDACTOR_QUICKJS_DEFAULT ON)
endif()
option(REDACTOR_QUICKJS "Build the QuickJS engine (JavaScript plugins, regex search)" ${REDACTOR_QUICKJS_DEFAULT})
if(REDACTOR_QUICKJS)
  add_library(quickjs STATIC
    vendored/quickjs/cutils.c
    vendored/quickjs/dtoa.c
    vendored/quickjs/libregexp.c
    vendored/quickjs/libunicode.c
    vendored/quickjs/quickjs.c)
  # Its VERSION file would shadow <version> on case-insensitive file systems (macOS),
  # so consumers see the folder only for "quickjs.h"-style includes.
  target_include_directories(quickjs PRIVATE vendored/quickjs)
  # Vendored upstream code: the const-discarding warning is not ours to fix.
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(quickjs PRIVATE -Wno-discarded-qualifiers)
  endif()
  if(MSVC)
    target_include_directories(quickjs INTERFACE vendored/quickjs)
  else()
    target_compile_options(quickjs INTERFACE -iquote ${CMAKE_CURRENT_SOURCE_DIR}/vendored/quickjs)
  endif()
  target_compile_definitions(quickjs PRIVATE _GNU_SOURCE CONFIG_VERSION="2026-09-29")
  # Android's libc provides pthread, so it has no separate library to link.
  if(UNIX AND NOT ANDROID)
    target_link_libraries(quickjs PRIVATE m pthread)
  endif()
  set(REDACTOR_QUICKJS_LIBRARIES quickjs)
else()
  set(REDACTOR_QUICKJS_LIBRARIES)
endif()

# Compiles a grammar's generated parser (plus its scanner, if it has one) into a
# static library. Extra arguments are additional include directories.
#
# To add a language: vendor the grammar, add an add_tree_sitter_grammar() call and
# an entry in TREE_SITTER_GRAMMARS below, then add a row to the language table in
# src/Ext/Treesitter.cpp and a highlights.scm under extensions/treesitter/ (plus an
# injections.scm next to it if the language embeds others).
function(add_tree_sitter_grammar name src_dir)
  set(sources ${src_dir}/parser.c)
  if(EXISTS ${src_dir}/scanner.c)
    list(APPEND sources ${src_dir}/scanner.c)
  endif()
  add_library(${name} STATIC ${sources})
  target_include_directories(${name} PRIVATE
    ${src_dir} ${ARGN}
    ${CMAKE_SOURCE_DIR}/vendored/tree-sitter/lib/include)
endfunction()

# Not the grammars' own CMakeLists: theirs regenerate src/parser.c in the
# submodule with whatever tree-sitter CLI is installed whenever the grammar
# looks newer than it (as after a checkout).
add_tree_sitter_grammar(tree-sitter-cpp    ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-cpp/src)
add_tree_sitter_grammar(tree-sitter-markdown        ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-md/tree-sitter-markdown/src)
add_tree_sitter_grammar(tree-sitter-markdown-inline ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-md/tree-sitter-markdown-inline/src)
add_tree_sitter_grammar(tree-sitter-html   ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-html/src)
add_tree_sitter_grammar(tree-sitter-typescript ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-typescript/typescript/src)
add_tree_sitter_grammar(tree-sitter-python ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-python/src)
add_tree_sitter_grammar(tree-sitter-php    ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-php/php/src
  ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-php/common)

# Download sources only — this grammar's own CMakeLists.txt defines a
# conflicting "tree-sitter-sql" target, and its parser.c/scanner.c aren't
# checked into the git repo (only this release tarball ships them
# pre-generated), so we can't use a plain submodule here like the other
# grammars.
set(_ts_sql_ver "0.3.11")
set(_ts_sql_dir "${CMAKE_BINARY_DIR}/_deps/tree-sitter-sql")
if(NOT EXISTS "${_ts_sql_dir}/src/parser.c")
  set(_ts_sql_archive "${CMAKE_BINARY_DIR}/_deps/tree-sitter-sql.tar.gz")
  file(DOWNLOAD
    "https://github.com/DerekStride/tree-sitter-sql/releases/download/v${_ts_sql_ver}/tree-sitter-sql-v${_ts_sql_ver}.tar.gz"
    "${_ts_sql_archive}"
    STATUS _ts_sql_status
  )
  list(GET _ts_sql_status 0 _ts_sql_err)
  if(_ts_sql_err)
    message(FATAL_ERROR "Failed to download tree-sitter-sql: ${_ts_sql_status}")
  endif()
  file(ARCHIVE_EXTRACT INPUT "${_ts_sql_archive}" DESTINATION "${_ts_sql_dir}")
  file(REMOVE "${_ts_sql_archive}")
endif()
add_tree_sitter_grammar(tree-sitter-sql ${_ts_sql_dir}/src)

add_tree_sitter_grammar(tree-sitter-json  ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-json/src)
add_tree_sitter_grammar(tree-sitter-toml  ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-toml/src)
add_tree_sitter_grammar(tree-sitter-astro ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-astro/src)
add_tree_sitter_grammar(tree-sitter-css   ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-css/src)
add_tree_sitter_grammar(tree-sitter-scss  ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-scss/src)
add_tree_sitter_grammar(tree-sitter-bash  ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-bash/src)
add_tree_sitter_grammar(tree-sitter-rust  ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-rust/src)
add_tree_sitter_grammar(tree-sitter-go    ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-go/src)
add_tree_sitter_grammar(tree-sitter-diff  ${CMAKE_SOURCE_DIR}/vendored/tree-sitter-diff/src)

# Every grammar the app links.
set(TREE_SITTER_GRAMMARS
  tree-sitter-cpp
  tree-sitter-markdown
  tree-sitter-markdown-inline
  tree-sitter-html
  tree-sitter-typescript
  tree-sitter-python
  tree-sitter-php
  tree-sitter-sql
  tree-sitter-json
  tree-sitter-toml
  tree-sitter-astro
  tree-sitter-css
  tree-sitter-scss
  tree-sitter-bash
  tree-sitter-rust
  tree-sitter-go
  tree-sitter-diff)

add_library(toml STATIC
  vendored/toml-c/toml.c)
# Vendored upstream code: the const-discarding warning is not ours to fix.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  target_compile_options(toml PRIVATE -Wno-discarded-qualifiers)
endif()

add_library(md4c STATIC
  vendored/md4c/src/md4c.c
  vendored/md4c/src/md4c-html.c
  vendored/md4c/src/entity.c)
target_include_directories(md4c PUBLIC
  vendored/md4c/src)

if(APPLE AND NOT CMAKE_PREFIX_PATH)
  set(SQLite3_ROOT "/opt/homebrew/opt/sqlite" "/usr/local/opt/sqlite")
endif()
find_package(SQLite3 QUIET)
if(SQLite3_FOUND AND NOT EMSCRIPTEN)
  add_library(sqlite3 ALIAS SQLite3::SQLite3)
else()
  include(FetchContent)
  FetchContent_Declare(
    sqlite3_amalgamation
    URL https://www.sqlite.org/2024/sqlite-amalgamation-3450300.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(sqlite3_amalgamation)
  add_library(sqlite3 STATIC
    ${sqlite3_amalgamation_SOURCE_DIR}/sqlite3.c)
  target_include_directories(sqlite3 PUBLIC
    ${sqlite3_amalgamation_SOURCE_DIR})
  target_compile_definitions(sqlite3 PRIVATE SQLITE_ENABLE_FTS5)
endif()

# Everything but the entry point, as unity files (one per module; the biggest
# modules are split in a few so they compile in parallel and an edit rebuilds
# less). Compiled once into redactor_core, which the app and unit_tests both
# link, so the tests link what ships.
set(REDACTOR_CORE_SOURCES
  src/Gfx/_amalgam.cpp
  src/Ext/_amalgam.cpp
  src/Ext/_amalgam_scripting.cpp
  src/Redactor/_amalgam.cpp
  src/Redactor/_amalgam_window.cpp
  src/Redactor/_amalgam_views.cpp
  src/Redactor/_amalgam_agent.cpp
  src/Basics/_amalgam.cpp
  src/UI/_amalgam.cpp
  src/Doctor/_amalgam.cpp
  src/TextEngine/_amalgam.cpp
  src/LSP/_amalgam.cpp
  src/Rpc/_amalgam.cpp
  src/Services/_amalgam.cpp
  src/DAP/_amalgam.cpp
  src/Acp/_amalgam.cpp
  src/Terminal/_amalgam.cpp
  src/A11y/_amalgam.cpp
)
# macOS accessibility backend is Objective-C++ and compiled on its own.
if(APPLE)
  list(APPEND REDACTOR_CORE_SOURCES src/A11y/NsAccessibility.mm)
endif()
add_library(redactor_core OBJECT ${REDACTOR_CORE_SOURCES})
target_include_directories(redactor_core PRIVATE src)
# SYSTEM: their headers' warnings aren't ours to fix (see REDACTOR_WARNING_FLAGS).
target_include_directories(redactor_core SYSTEM PRIVATE
  vendored/toml-c
  vendored/cJSON
  vendored/tree-sitter/lib/include
  ${XDIFF_DIR}
  vendored/sqlite
  ${WASM3_DIR}/source
  vendored/umka/src
  vendored/lua
)
target_compile_definitions(redactor_core PRIVATE REDACTOR_QUICKJS=$<BOOL:${REDACTOR_QUICKJS}>)
target_compile_definitions(redactor_core PRIVATE REDACTOR_VERSION="${PROJECT_VERSION}")
target_compile_options(redactor_core PRIVATE ${REDACTOR_WARNING_FLAGS})
# unit_tests force-enables assert() (see -UNDEBUG there); the core used to be
# compiled into the tests with it, so keep its asserts on in every build but
# the shipped ones.
target_compile_options(redactor_core PRIVATE $<$<NOT:$<CONFIG:Release,MinSizeRel>>:-UNDEBUG>)
if(ANDROID)
  # Linked into the app's shared library.
  set_target_properties(redactor_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

set(SOURCES src/Boot/Boot_Redactor.cpp)

if(EMSCRIPTEN)
  set(CMAKE_EXECUTABLE_SUFFIX ".html")
endif()

if(ANDROID)
  add_library(${PROJECT_NAME} SHARED ${SOURCES})
else()
  add_executable(${PROJECT_NAME} ${SOURCES})
endif()
target_include_directories(${PROJECT_NAME} PRIVATE src)
# SYSTEM: their headers' warnings aren't ours to fix (see REDACTOR_WARNING_FLAGS).
target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE
  vendored/toml-c
  vendored/cJSON
  vendored/tree-sitter/lib/include
  ${XDIFF_DIR}
  vendored/sqlite
  vendored/umka/src
  vendored/lua
)
target_link_libraries(${PROJECT_NAME} PRIVATE lua ${REDACTOR_QUICKJS_LIBRARIES})
target_compile_definitions(${PROJECT_NAME} PRIVATE REDACTOR_QUICKJS=$<BOOL:${REDACTOR_QUICKJS}>)
target_compile_options(${PROJECT_NAME} PRIVATE ${REDACTOR_WARNING_FLAGS})

option(USE_ASAN "Enable AddressSanitizer" OFF)
option(USE_TSAN "Enable ThreadSanitizer" OFF)
option(REDACTOR_COVERAGE "Instrument unit_tests with gcov/llvm-cov code coverage" OFF)

if (USE_ASAN)
  target_compile_options(redactor_core PRIVATE -fsanitize=address -fno-omit-frame-pointer)
  target_compile_options(${PROJECT_NAME} PRIVATE -fsanitize=address -fno-omit-frame-pointer)
  target_link_options(${PROJECT_NAME} PRIVATE -fsanitize=address)
elseif (USE_TSAN)
  target_compile_options(redactor_core PRIVATE -fsanitize=thread)
  target_compile_options(${PROJECT_NAME} PRIVATE -fsanitize=thread)
  target_link_options(${PROJECT_NAME} PRIVATE -fsanitize=thread)
endif()

option(REDACTOR_FULLSCREEN_WEB "Render full application filling browser viewport" ON)

if(EMSCRIPTEN)
  if(REDACTOR_FULLSCREEN_WEB)
    target_link_options(${PROJECT_NAME} PRIVATE "--shell-file" "${CMAKE_SOURCE_DIR}/misc/shell_web.html")
    # Relink when only the shell changes (it's an input to the link, not a source).
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS "${CMAKE_SOURCE_DIR}/misc/shell_web.html")
  endif()
  # Lets the browser decode the preloaded PNGs (see ResLoader::Load).
  target_link_options(${PROJECT_NAME} PRIVATE "--use-preload-plugins")
  # Emscripten's default heap is a fixed 16 MB, and running past it is a hard
  # "Aborted(OOM)" that kills the page (opening a 315 KB CSV was enough). Let it grow.
  target_link_options(${PROJECT_NAME} PRIVATE "-sALLOW_MEMORY_GROWTH=1")
  target_link_libraries(${PROJECT_NAME} PRIVATE "--preload-file ${CMAKE_SOURCE_DIR}/assets@/assets")
  # The tree-sitter highlight queries (and the bundled plugins) live here; without
  # them opening any C++/Markdown/Python/... file was a fatal "Failed to open
  # highlighter scheme" in the browser.
  target_link_libraries(${PROJECT_NAME} PRIVATE "--preload-file ${CMAKE_SOURCE_DIR}/extensions@/extensions")
  target_link_libraries(${PROJECT_NAME} PRIVATE "--preload-file ${CMAKE_SOURCE_DIR}/redactor.toml@/redactor.toml")
  # Virtual file system: the shell mounts an IndexedDB-backed /workspace (so
  # edits survive reloads) and fills it from /seed on a visitor's first load.
  target_link_libraries(${PROJECT_NAME} PRIVATE "--preload-file ${CMAKE_SOURCE_DIR}/misc/web_workspace@/seed")
  # Files that redactor.html?embed=<name> shows on their own, editor only
  # (the landing page's hero). They are opened in place, not persisted.
  target_link_libraries(${PROJECT_NAME} PRIVATE "--preload-file ${CMAKE_SOURCE_DIR}/misc/web_embed@/embed")
  target_link_options(${PROJECT_NAME} PRIVATE "-lidbfs.js" "-sEXPORTED_RUNTIME_METHODS=FS,IDBFS,addRunDependency,removeRunDependency")
else()
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E create_symlink
      "${CMAKE_SOURCE_DIR}/assets" "${CMAKE_BINARY_DIR}/assets"
  )
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E create_symlink
      "${CMAKE_SOURCE_DIR}/extensions" "${CMAKE_BINARY_DIR}/extensions"
  )
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E create_symlink
      "${CMAKE_SOURCE_DIR}/courses" "${CMAKE_BINARY_DIR}/courses"
  )
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E create_symlink
      "${CMAKE_BINARY_DIR}/compile_commands.json" "${CMAKE_SOURCE_DIR}/compile_commands.json"
  )
  # The default settings; the app saves the user's to their own config folder.
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E copy
      "${CMAKE_SOURCE_DIR}/redactor.toml" "${CMAKE_BINARY_DIR}/redactor.toml"
  )
  if(NOT ANDROID)
    add_custom_command(
      TARGET ${PROJECT_NAME} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${PROJECT_NAME}>" "${CMAKE_BINARY_DIR}/redactor"
      VERBATIM
    )
  endif()
endif()

# Accessibility backend: desktop Linux talks to screen readers over AT-SPI,
# which rides on libdbus. When dbus is present, compile the real AT-SPI backend
# (REDACTOR_A11Y_ATSPI) and link it; otherwise the backend falls back to an
# inert stub and the app runs with no accessibility (never a hard failure).
set(REDACTOR_A11Y_LIBS "")
if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT EMSCRIPTEN)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(DBUS QUIET dbus-1)
  endif()
  if(DBUS_FOUND)
    target_compile_definitions(redactor_core PRIVATE REDACTOR_A11Y_ATSPI=1)
    target_include_directories(redactor_core SYSTEM PRIVATE ${DBUS_INCLUDE_DIRS})
    set(REDACTOR_A11Y_LIBS ${DBUS_LIBRARIES})
  else()
    message(STATUS "libdbus not found: building without AT-SPI accessibility")
  endif()
endif()

if(EMSCRIPTEN)
  set(COMMON_LIBRARIES m3 umka toml tree-sitter ${TREE_SITTER_GRAMMARS} cJSON sqlite3 md4c)
  target_link_libraries(${PROJECT_NAME} PRIVATE ${COMMON_LIBRARIES})
  target_compile_definitions(${PROJECT_NAME} PRIVATE REDACTOR_WEB=1)
  target_compile_definitions(redactor_core PRIVATE REDACTOR_WEB=1)
elseif(WIN32)
  set(COMMON_LIBRARIES
    SDL3::SDL3 SDL3_ttf::SDL3_ttf SDL3_image::SDL3_image m3 umka toml tree-sitter ${TREE_SITTER_GRAMMARS} cJSON sqlite3 ixwebsocket md4c uiautomationcore ole32)
  x_copy_file($<TARGET_FILE:SDL3_image::SDL3_image> $<TARGET_FILE_DIR:${PROJECT_NAME}>)
  x_copy_file($<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:${PROJECT_NAME}>)
  x_copy_file($<TARGET_FILE:SDL3_ttf::SDL3_ttf> $<TARGET_FILE_DIR:${PROJECT_NAME}>)
  target_link_libraries(${PROJECT_NAME} PRIVATE ${COMMON_LIBRARIES})
else()
  set(COMMON_LIBRARIES
    SDL3::SDL3 SDL3_ttf::SDL3_ttf SDL3_image::SDL3_image m3 umka toml tree-sitter ${TREE_SITTER_GRAMMARS} cJSON sqlite3 ixwebsocket md4c)
  if(APPLE)
    target_link_libraries(${PROJECT_NAME} PRIVATE ${COMMON_LIBRARIES} m "-framework CoreServices" "-framework CoreFoundation" "-framework AppKit")
  elseif(ANDROID)
    target_link_libraries(${PROJECT_NAME} PRIVATE ${COMMON_LIBRARIES} m log)
  else()
    target_link_libraries(${PROJECT_NAME} PRIVATE ${COMMON_LIBRARIES} m ${REDACTOR_A11Y_LIBS})
  endif()
endif()
# PUBLIC: the core's objects need these at link time, and their include
# directories at compile time.
target_link_libraries(redactor_core PUBLIC ${COMMON_LIBRARIES} lua ${REDACTOR_QUICKJS_LIBRARIES} ${REDACTOR_A11Y_LIBS})
target_link_libraries(${PROJECT_NAME} PRIVATE redactor_core)

add_executable(unit_tests
  tests/main_test.cpp
  tests/test_runner.cpp
  tests/benchmark_runner.cpp
  tests/test_bench_core.cpp
  tests/test_bench_extension.cpp
  tests/test_bench_editor.cpp
  tests/prof_frame_allocs.cpp
  tests/test_buffer.cpp
  tests/test_editor.cpp
  tests/test_content_view.cpp
  tests/test_web_page_view.cpp
  tests/test_csv.cpp
  tests/test_table_view.cpp
  tests/test_merge_view.cpp
  tests/test_tabs.cpp
  tests/test_lsp.cpp
  tests/test_terminal.cpp
  tests/test_git.cpp
  tests/test_pr_service.cpp
  tests/test_github_host.cpp
  tests/test_git_host.cpp
  tests/test_script_parsers.cpp
  tests/test_search.cpp
  tests/test_crash_recovery.cpp
  tests/test_workspace_fs.cpp
  tests/test_spawn_hygiene.cpp
  tests/test_sessions.cpp
  tests/test_claude_bridge.cpp
  tests/test_redactor_server.cpp
  tests/test_remote_client.cpp
  tests/test_remote_lsp_dap.cpp
  tests/test_remote_lsp_relay.cpp
  tests/test_remote_vfs.cpp
  tests/test_remote_git.cpp
  tests/test_remote_terminal.cpp
  tests/test_accessory_bar.cpp
  tests/test_llm_service.cpp
  tests/test_markdown_and_ext.cpp
  tests/test_basics_and_structures.cpp
  tests/test_main_inbox.cpp
  tests/test_dap.cpp
  tests/test_fuzzing.cpp
  tests/test_headless_runner.cpp
  tests/test_plugins_and_settings.cpp
  tests/test_docking_and_design_system.cpp
  tests/test_raii.cpp
  tests/test_declarative_ui.cpp
  tests/test_text_input.cpp
  tests/test_focus_scrollbar.cpp
  tests/test_layout_fit.cpp
  tests/test_ui_builder.cpp
  tests/test_vim_engine.cpp
  tests/test_vim_keys.cpp
  tests/test_review_hunks.cpp
  tests/test_merge_align.cpp
  tests/test_roadmap.cpp
  tests/test_acp_client.cpp
  tests/test_real_agent.cpp
  tests/test_usage_history.cpp
  tests/test_claude_code_config.cpp
  tests/test_config.cpp
  tests/test_lua_sqlite.cpp
  tests/test_umka_sqlite.cpp
  tests/test_doc_detect.cpp
  tests/test_markdown_layout.cpp
  tests/test_markdown_images.cpp
  tests/test_text_area.cpp
  tests/test_scrollbar.cpp
  tests/test_theme.cpp
  tests/test_save_fidelity.cpp
  tests/test_keymap.cpp
  tests/test_fonts.cpp
  tests/test_lsp_service.cpp
  tests/test_disk_sync.cpp
  tests/test_app_window.cpp
  tests/test_app_window_commands.cpp
  tests/test_app_editor_commands.cpp
  tests/test_app_layout_commands.cpp
  tests/test_app_autosave.cpp
  tests/test_app_lessons.cpp
  tests/test_replace_in_files.cpp
  tests/test_whitespace_guides.cpp
  tests/test_spellcheck.cpp
  tests/test_hex_view.cpp
  tests/test_sticky_scroll_breadcrumbs.cpp
  tests/test_print.cpp
  tests/test_bookmarks.cpp
  tests/test_join_lines_large_files_keymaps.cpp
  tests/test_layering.cpp
  tests/test_ext_call_scope.cpp
  tests/test_plugin_activation.cpp
  tests/test_app_sqlite.cpp
  tests/test_app_agent.cpp
  tests/test_app_editing.cpp
  tests/test_app_ime.cpp
  tests/test_app_render_on_demand.cpp
  tests/test_app_terminal.cpp
  tests/test_app_ui.cpp
  tests/test_app_lifecycle.cpp
  tests/test_app_lsp.cpp
  tests/test_app_debugger.cpp
  tests/test_app_window_events.cpp
)
target_link_libraries(unit_tests PRIVATE redactor_core)
# The tests that run Umka programs (the lessons, tasks' "@umka") use the umka
# built next to the test binary.
if(TARGET umka-cli)
  add_dependencies(unit_tests umka-cli)
endif()
target_include_directories(unit_tests PRIVATE src)
target_include_directories(unit_tests SYSTEM PRIVATE
  vendored/toml-c
  vendored/cJSON
  vendored/tree-sitter/lib/include
  ${XDIFF_DIR}
  vendored/sqlite
  ${WASM3_DIR}/source
  vendored/umka/src
  vendored/lua
)
target_link_libraries(unit_tests PRIVATE lua ${REDACTOR_QUICKJS_LIBRARIES})
target_compile_definitions(unit_tests PRIVATE REDACTOR_QUICKJS=$<BOOL:${REDACTOR_QUICKJS}>)
if(REDACTOR_QUICKJS)
  target_sources(unit_tests PRIVATE tests/test_quickjs_runner.cpp)
endif()
target_compile_options(unit_tests PRIVATE ${REDACTOR_WARNING_FLAGS})
if (USE_ASAN)
  target_compile_options(unit_tests PRIVATE -fsanitize=address -fno-omit-frame-pointer)
  target_link_options(unit_tests PRIVATE -fsanitize=address)
elseif (USE_TSAN)
  target_compile_options(unit_tests PRIVATE -fsanitize=thread)
  target_link_options(unit_tests PRIVATE -fsanitize=thread)
endif()

if (REDACTOR_COVERAGE)
  # The core is what coverage is measured on; INTERFACE puts --coverage on the
  # link of everything that links it (the app too).
  # GCC's own exec saves the counters in the forked child first, and prints any
  # error doing it to the child's stderr: in a terminal test, on its screen.
  target_compile_options(redactor_core PRIVATE --coverage -fno-inline -fno-inline-small-functions -fno-default-inline
                         -fno-builtin-execve -fno-builtin-execvp)
  target_link_options(redactor_core INTERFACE --coverage)
  target_compile_options(unit_tests PRIVATE --coverage -fno-inline -fno-inline-small-functions -fno-default-inline
                         -fno-builtin-execve -fno-builtin-execvp)
  target_link_options(unit_tests PRIVATE --coverage)
endif()

# The default local build type (RelWithDebInfo, see CMAKE_BUILD_TYPE above)
# defines NDEBUG, which silently compiles every assert() in the test suite
# to a no-op — a test can "pass" locally while its assertions never ran at
# all. CI only catches this because it explicitly builds Debug. Force
# assertions on for this target regardless of build type so a plain local
# build is trustworthy too.
target_compile_options(unit_tests PRIVATE -UNDEBUG)

if(WIN32)
  target_link_libraries(unit_tests PRIVATE ${COMMON_LIBRARIES})
elseif(APPLE)
  target_link_libraries(unit_tests PRIVATE ${COMMON_LIBRARIES} m "-framework CoreServices" "-framework CoreFoundation")
else()
  target_link_libraries(unit_tests PRIVATE ${COMMON_LIBRARIES} m)
endif()

# From the source root: some tests read extensions/ and assets/ relative to it
# (and skip when they can't).
add_custom_target(run_tests
  COMMAND $<TARGET_FILE:unit_tests>
  DEPENDS unit_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  COMMENT "Running unit tests"
)


# redactor-live: runs a C++ program and swaps saved functions into it. A program of
# its own, since it links clang, and only built where clang's development files are.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" AND NOT ANDROID)
  add_subdirectory(src/Live)
endif()

# libFuzzer targets in fuzz/ (see fuzz/README.md). Clang only; a build of its
# own, since the whole core is compiled with ASan, UBSan and fuzzer coverage:
#   CC=clang CXX=clang++ cmake -B build-fuzz -DREDACTOR_FUZZ=ON -DSDL_OPENGLES=OFF
#   cmake --build build-fuzz --target fuzz_all
option(REDACTOR_FUZZ "Build the libFuzzer targets in fuzz/ (clang, ASan + UBSan)" OFF)
if(REDACTOR_FUZZ)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "REDACTOR_FUZZ needs clang (libFuzzer): configure with CC=clang CXX=clang++")
  endif()
  set(REDACTOR_FUZZ_SANITIZERS address,undefined)
  target_compile_options(redactor_core PRIVATE
    -fsanitize=fuzzer-no-link,${REDACTOR_FUZZ_SANITIZERS} -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)
  target_link_options(redactor_core INTERFACE -fsanitize=${REDACTOR_FUZZ_SANITIZERS})
  set(REDACTOR_FUZZ_TARGETS vt csv query_origin server)
  add_custom_target(fuzz_all)
  foreach(name ${REDACTOR_FUZZ_TARGETS})
    add_executable(fuzz_${name} fuzz/fuzz_${name}.cpp)
    target_include_directories(fuzz_${name} PRIVATE src)
    target_include_directories(fuzz_${name} SYSTEM PRIVATE vendored/cJSON vendored/toml-c)
    target_link_libraries(fuzz_${name} PRIVATE redactor_core lua ${REDACTOR_QUICKJS_LIBRARIES} ${COMMON_LIBRARIES})
    if(NOT WIN32)
      target_link_libraries(fuzz_${name} PRIVATE m)
    endif()
    target_compile_options(fuzz_${name} PRIVATE
      -fsanitize=fuzzer,${REDACTOR_FUZZ_SANITIZERS} -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)
    target_link_options(fuzz_${name} PRIVATE -fsanitize=fuzzer,${REDACTOR_FUZZ_SANITIZERS})
    add_dependencies(fuzz_all fuzz_${name})
  endforeach()
endif()
