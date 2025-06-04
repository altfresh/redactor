#include "Extension.hpp"
#include "Redactor/FS.hpp"
#include <stdlib.h>
#include "Doctor/Doctor.hpp"
#include "Basics/StrBuf.hpp"

#include "toml.h"

void _AddExtension(extension_host *Host, extension Ext)
{
    Host->Extensions = (extension *)realloc(Host->Extensions, (Host->ExtensionCount + 1) * sizeof(extension));
    Host->Extensions[Host->ExtensionCount++] = Ext;
}

extension_host extension_host::Create()
{
    extension_host Host = {};
    Host.Extensions = nullptr;
    Host.ExtensionCount = 0;
    Host.str_buf = StrBuf::Create(1<<16);
    return Host;
}

void extension_host::Destroy()
{
    str_buf.Destroy();
    free(Extensions);
}

void extension_host::LoadDirectory(Str Path)
{
    Doctor::LogInfo("Loading extensions from: %s", Path.data);

    if (!FS_IsDir((const char*)Path.data))
    {
        Doctor::LogError("Not a directory: %s", Path.data);
        return;
    }
 
    fs_entry_list Dirs = FS_ListDir((const char*)Path.data);
    StrBuf TempBuf = StrBuf::Create(1<<16);

    if (Dirs.Count == 0)
    {
        Doctor::LogInfo("The extensions directory (%s) is empty.", Path.data);
        return;
    }

    for (UZ i = 0; i < Dirs.Count; ++i)
    {
        fs_entry *Entry = &Dirs.Entries[i];
        if (!Entry->IsDirectory)
        {
            Doctor::LogWarning("Some random file in extensions directory: %s", Entry->Path);
            continue;
        }

        Str TomlPath = TempBuf.AddFormat("%s/extension.toml\n", Entry->Path);
        fs_raw_file TomlFile = FS_ReadRawFile(TomlPath);
        if (TomlFile.Size == 0)
        {
            Doctor::LogError("No extension.toml file found in extension: %s", Entry->Path);
            continue;
        }

        char ErrorBuf[256];
        toml_table_t *toml = toml_parse((char*)TomlFile.Data, ErrorBuf, sizeof(ErrorBuf));

        if (toml == nullptr)
        {
            FS_FreeRawFile(&TomlFile);
            Doctor::LogError("Failed to parse extension.toml file: %s", ErrorBuf);
            continue;
        }

        toml_table_t *Extension = toml_table_table(toml, "extension");
        if (Extension == nullptr)
        {
            FS_FreeRawFile(&TomlFile);
            toml_free(toml);
            Doctor::LogError("No extension table found in extension.toml file: %s", Entry->Path);
            continue;
        }

        toml_value_t Name = toml_table_string(Extension, "name");
        if (!Name.ok)
        {
            FS_FreeRawFile(&TomlFile);
            toml_free(toml);
            Doctor::LogError("No extension.name found in extension.toml file: %s", Entry->Path);
            continue;
        }

        extension Ext = {};
        Ext.Name = str_buf.AddCstr(Name.u.s);
        Ext.Path = str_buf.AddCstr(Entry->Path);
        Ext.IsEnabled = true;
        _AddExtension(this, Ext);

        FS_FreeRawFile(&TomlFile);
        toml_free(toml);
    }
    FS_EntryListFree(&Dirs);
    TempBuf.Destroy();
}