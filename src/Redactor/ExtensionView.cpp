#include "ExtensionView.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Button.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include "Basics/TempStringBuf.hpp"

void ExtensionView::Draw(RedactorWindow &window, UiBuilder &ui, Editor &editor, F32 width)
{
  constexpr F32 PAD = 20, MAX_W = 820;
  Ext *ext = nullptr;
  for (auto &e : window.app->ext_host.extensions) {
    if (e.name == editor.extension_name) { ext = &e; break; }
  }

  // The README, read again when it changes on disk.
  const std::string *readme = nullptr;
  if (ext) {
    std::error_code ec;
    std::string path = ext->path + "/README.md";
    auto modified = std::filesystem::last_write_time(path, ec);
    auto it = this->readmes.find(ext->name);
    if (!ec && (it == this->readmes.end() || it->second.modified != modified)) {
      auto text = FS::ReadRawFileString(path);
      it = text ? this->readmes.insert_or_assign(ext->name, Readme{std::move(*text), modified}).first
                : this->readmes.end();
    }
    if (!ec && it != this->readmes.end()) readme = &it->second.text;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetColor(ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.background"), {0x222222FF}).color});

    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(PAD, PAD);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.MediaText("font.ui", "Extension: " + editor.extension_name, 0xFFFFFFFF);
        ui.Spring(1.0f);
        if (ext && Button(ui, ext->is_enabled ? "Deactivate" : "Activate")) {
          ext->is_enabled = !ext->is_enabled;
        }
      ui.End();
      ui.SetBorder(0, 0, 0, 0x444444FF);
    ui.End();

    ui.BeginColumn();
      ui.SetID(TempStringBuf::Fmt("extension_view_scroll_%s", editor.extension_name.c_str()).data);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      bool shown_before = window.focus.Get(ui.current->hash) != nullptr;
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      F32 &scroll_y = this->scroll_y[editor.extension_name];
      FocusElement &scroll = window.focus.GetOrCreate(ui.current->hash);
      if (shown_before) scroll_y = scroll.scroll.y; // as the last layout left it
      else scroll.scroll.y = scroll_y;              // shown again: where it was
      ui.SetInteractive(false); // scroll container must not steal hover from links
      ui.SetPadding(PAD, PAD);
      if (readme) {
        MarkdownView::Options options;
        // A README's paths are its extension's (`main.um`), or else from the
        // app's folder (`docs/UMKA_PLUGIN_API.md`).
        options.on_link = [&window, path = ext->path](const std::string &link) {
          MarkdownView::OpenLink(window, link, {path, Paths::ResourceRoot()});
        };
        // Room for the scrollbar; long lines are hard to read, so not wider than MAX_W.
        F32 text_w = Math::Max(100.0f, Math::Min(MAX_W, width - 2 * PAD - 12));
        this->markdown.Put(window, ui, std::hash<std::string>{}(editor.extension_name), *readme, text_w, options);
      } else {
        ui.MediaText("font.ui", "This extension has no README.md.", 0x888888FF);
      }
    ui.End();
  ui.End();
}
