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
// root (on the web build "/", where the files are preloaded). Absolute paths
// pass through unchanged.
auto Resource(std::string_view rel) -> std::string;

// A program that ships with the app (the `umka` command): next to the
// executable, in the directory above it (build/Release/redactor -> build/),
// or in the resource root; `name.exe` is tried too. "" when there is none, so
// a caller can fall back on whatever the PATH has.
auto FindBundledTool(std::string_view name, std::string_view exe_dir, std::string_view resource_root) -> std::string;

// FindBundledTool for the running process.
auto BundledTool(std::string_view name) -> std::string;

// The redactor.toml that comes with the app, in the resource root: the
// default settings. The app never writes it.
auto DefaultConfigFile() -> std::string;

// The user's own redactor.toml, read over the defaults and where the app
// saves settings. Empty when there's no home folder to put it in.
//   Linux and the rest: $XDG_CONFIG_HOME/redactor, else ~/.config/redactor
//   macOS: ~/Library/Application Support/Redactor
//   Windows: %APPDATA%\Redactor
//   web: /config, kept only until the page is closed
auto UserConfigFile() -> std::string;

// Another per-user file of the app's, next to redactor.toml (state that isn't
// a setting, such as the agent usage history). Empty when UserConfigFile is.
auto UserStateFile(std::string_view name) -> std::string;

}
