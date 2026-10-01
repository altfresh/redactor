#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "ClaudeBridge.hpp"
#include "TextEngine/Editor.hpp"
#include "cJSON.h"
#include <string>

static std::string _cJSON_PrintUnformatted_And_Free(cJSON *root) {
    char *str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string res = str ? str : "";
    if (str) free(str);
    return res;
}

void WireClaudeBridge(RedactorApp &app) {
    app.claude_bridge.delegates.getCurrentSelection = [&app]() -> std::string {
        cJSON *root = cJSON_CreateObject();
        if (app.windows.empty() || !app.windows[0]->GetEditor()) {
            cJSON_AddStringToObject(root, "file", "");
            cJSON_AddNullToObject(root, "selection");
            cJSON_AddStringToObject(root, "selectedText", "");
            return _cJSON_PrintUnformatted_And_Free(root);
        }
        Editor *ed = app.windows[0]->GetEditor();
        cJSON_AddStringToObject(root, "file", ed->file_target.filename.c_str());
        
        cJSON *sel = cJSON_CreateObject();
        cJSON *start = cJSON_CreateObject();
        cJSON_AddNumberToObject(start, "line", ed->cursor_b.line);
        cJSON_AddNumberToObject(start, "column", ed->cursor_b.column);
        cJSON_AddItemToObject(sel, "start", start);
        
        cJSON *end = cJSON_CreateObject();
        cJSON_AddNumberToObject(end, "line", ed->cursor_a.line);
        cJSON_AddNumberToObject(end, "column", ed->cursor_a.column);
        cJSON_AddItemToObject(sel, "end", end);
        cJSON_AddItemToObject(root, "selection", sel);
        
        BufferRange r = {ed->cursor_b, ed->cursor_a};
        if (r.from > r.to) std::swap(r.from, r.to);
        std::string text = ed->buffer.GetRange(r);
        cJSON_AddStringToObject(root, "selectedText", text.c_str());
        
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    app.claude_bridge.delegates.getOpenEditors = [&app]() -> std::string {
        cJSON *root = cJSON_CreateObject();
        cJSON *arr = cJSON_CreateArray();
        if (!app.windows.empty()) {
            // just iterate docks and find files
            for (auto *leaf : app.windows[0]->dock.GetAllLeaves()) {
                if (leaf->editor_index >= 0) {
                    if (Editor *ed = app.editor_controller.GetEditorAt(leaf->editor_index)) {
                        cJSON_AddItemToArray(arr, cJSON_CreateString(ed->file_target.filename.c_str()));
                    }
                }
            }
        }
        cJSON_AddItemToObject(root, "editors", arr);
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    app.claude_bridge.delegates.getWorkspaceFolders = [&app]() -> std::string {
        cJSON *root = cJSON_CreateObject();
        cJSON *arr = cJSON_CreateArray();
        cJSON_AddItemToArray(arr, cJSON_CreateString(app.claude_bridge.workspace_dir.c_str()));
        cJSON_AddItemToObject(root, "folders", arr);
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    app.claude_bridge.delegates.openFile = [&app](const std::string &path, int line, int col) -> std::string {
        cJSON *root = cJSON_CreateObject();
        if (app.windows.empty()) {
            cJSON_AddBoolToObject(root, "success", false);
            cJSON_AddStringToObject(root, "error", "No active window");
            return _cJSON_PrintUnformatted_And_Free(root);
        }
        TryOpenFile(*app.windows[0], path);
        if (Editor *ed = app.windows[0]->GetEditor()) {
            if (line > 0) {
                // MCP lines are usually 1-indexed, but redactor is 0-indexed internally
                int l = std::max(0, line - 1);
                int c = std::max(0, col - 1);
                ed->cursor_a = {l, c};
                ed->cursor_b = {l, c};
                ed->CenterScrollToCursor();
            }
        }
        cJSON_AddBoolToObject(root, "success", true);
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    app.claude_bridge.delegates.saveDocument = [&app](const std::string &path) -> std::string {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddBoolToObject(root, "success", true);
        // find editor with this path and save it
        if (!app.windows.empty()) {
            for (auto *leaf : app.windows[0]->dock.GetAllLeaves()) {
                if (leaf->editor_index >= 0) {
                    if (Editor *ed = app.editor_controller.GetEditorAt(leaf->editor_index)) {
                        if (ed->file_target.filename == path) {
                            ed->Save();
                        }
                    }
                }
            }
        }
        return _cJSON_PrintUnformatted_And_Free(root);
    };
}
