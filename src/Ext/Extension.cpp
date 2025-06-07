#include "Extension.hpp"
#include "Redactor/FS.hpp"
#include <stdlib.h>
#include "Doctor/Doctor.hpp"
#include "Basics/StrBuf.hpp"

#include "toml.h"

void _AddExtension(ExtHost *host, Ext ext)
{
  host->extensions = (Ext *)realloc(host->extensions, (host->extensions_count + 1) * sizeof(Ext));
  host->extensions[host->extensions_count++] = ext;
}

ExtHost ExtHost::Create()
{
  ExtHost host = {};
  host.extensions = nullptr;
  host.extensions_count = 0;
  host.str_buf = StrBuf::Create(1<<16);
  return host;
}

void ExtHost::Destroy()
{
  str_buf.Destroy();
  free(extensions);
}

void ExtHost::LoadDirectory(Str Path)
{
  Doctor::LogInfo("Loading extensions from: %s", Path.data);

  if (!FS_IsDir(Path)) {
    Doctor::LogError("Not a directory: %s", Path.data);
    return;
  }

  FsEntryList dirs = FS_ListDir(Path);
  StrBuf tmp_buf = StrBuf::Create(1<<16);

  if (dirs.count == 0) {
    Doctor::LogInfo("The extensions directory (%s) is empty.", Path.data);
    return;
  }

  for (UZ i = 0; i < dirs.count; ++i) {
    FsEntry *entry = &dirs.entries[i];
    if (!entry->is_dir) {
      Doctor::LogWarning("Some random file in extensions directory: %s", entry->path);
      continue;
    }

    Str toml_path = tmp_buf.AddFormat("%s/extension.toml\n", entry->path);
    FsRawFile toml_file = FS_ReadRawFile(toml_path);
    if (toml_file.size == 0) {
      Doctor::LogError("No extension.toml file found in extension: %s", entry->path);
      continue;
    }

    char error_buf[256];
    toml_table_t *toml = toml_parse((char*)toml_file.data, error_buf, sizeof(error_buf));

    if (toml == nullptr) {
      FS_FreeRawFile(&toml_file);
      Doctor::LogError("Failed to parse extension.toml file: %s", error_buf);
      continue;
    }

    toml_table_t *extension = toml_table_table(toml, "extension");
    if (extension == nullptr) {
      FS_FreeRawFile(&toml_file);
      toml_free(toml);
      Doctor::LogError("No extension table found in extension.toml file: %s", entry->path);
      continue;
    }

    toml_value_t name = toml_table_string(extension, "name");
    if (!name.ok) {
      FS_FreeRawFile(&toml_file);
      toml_free(toml);
      Doctor::LogError("No extension.name found in extension.toml file: %s", entry->path);
      continue;
    }

    Ext ext = {};
    ext.name = str_buf.AddCstr(name.u.s);
    ext.path = str_buf.AddCstr(entry->path);
    ext.is_enabled = true;
    _AddExtension(this, ext);

    FS_FreeRawFile(&toml_file);
    toml_free(toml);
  }
  FS_EntryListFree(&dirs);
  tmp_buf.Destroy();
}