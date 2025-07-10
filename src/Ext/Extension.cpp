#include "Extension.hpp"
#include "Redactor/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "toml.h"

void ExtHost::LoadDirectory(std::string_view path)
{
  Doctor::LogInfo("Loading extensions from: %.*s", (int)path.size(), path.data());

  if (!FS_IsDir(path)) {
    Doctor::LogError("Not a directory: %.*s", (int)path.size(), path.data());
    return;
  }

  std::vector<FsEntry> entries = FS_ListDir(path);

  if (entries.size() == 0) {
    Doctor::LogInfo("The extensions directory (%.*s) is empty.", (int)path.size(), path.data());
    return;
  }

  for (auto &entry : entries) {
    if (!entry.is_dir) {
      Doctor::LogWarning("Some random file in extensions directory: %s", entry.path.c_str());
      continue;
    }

    auto toml_path = entry.path + "/extension.toml";
    auto toml_file_ = FS_ReadRawFile(toml_path);
    if (!toml_file_.has_value()) {
      Doctor::LogError("No extension.toml file found in extension: %s", entry.path.c_str());
      continue;
    }

    auto toml_file = toml_file_.value();

    char error_buf[256];
    toml_table_t *toml = toml_parse((char*)toml_file.data(), error_buf, sizeof(error_buf));

    if (toml == nullptr) {
      Doctor::LogError("Failed to parse extension.toml file: %s", error_buf);
      continue;
    }

    toml_table_t *extension = toml_table_table(toml, "extension");
    if (extension == nullptr) {
      toml_free(toml);
      Doctor::LogError("No extension table found in extension.toml file: %s", entry.path.c_str());
      continue;
    }

    toml_value_t name = toml_table_string(extension, "name");
    if (!name.ok) {
      toml_free(toml);
      Doctor::LogError("No extension.name found in extension.toml file: %s", entry.path.c_str());
      continue;
    }

    extensions.push_back(Ext{
      .name = name.u.s,
      .path = std::move(entry.path),
      .is_enabled = true
    });

    toml_free(toml);
  }
}