#pragma once

#include <string>
#include <string_view>

// Where the app's bundled files live (assets/, extensions/, models/, and the
// redactor.toml config), independent of the directory it was launched from.
namespace Paths
{

// Picks the directory that holds assets/icons2.png, trying in order:
//   1. `cwd`: keeps the long-standing "run it from the build directory" flow
//      working exactly as before.
//   2. `exe_dir`: an installed or packaged layout, or launching the binary
//      from any other directory.
//   3. the parent of `exe_dir`: build/Release/redactor -> build/.
// Returns "" when `cwd` is the root (paths stay relative, as they always were)
// and also when nothing matches (the old behaviour: fail to find files).
auto FindResourceRoot(std::string_view cwd, std::string_view exe_dir) -> std::string;

// FindResourceRoot for the running process, computed once.
auto ResourceRoot() -> const std::string &;

// Resolves a bundled-file path such as "assets/logo.png" against the resource
// root. Absolute paths and everything on the web build pass through unchanged.
auto Resource(std::string_view rel) -> std::string;

// The user-editable config file, "redactor.toml" inside the resource root.
auto ConfigFile() -> std::string;

}
