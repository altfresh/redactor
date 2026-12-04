#include "ExtensionView.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Button.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include "Basics/TempStringBuf.hpp"
#include <algorithm>

bool SetExtensionEnabled(RedactorApp &app, const std::string &name, bool enabled)
{
  bool now = app.ext_host.SetPluginEnabled(name, enabled);
  bool by_default = true;
  for (const Ext &ext : app.ext_host.extensions) {
    if (ext.name == name) by_default = ext.manifest.enabled;
  }
  // Only a choice that differs from the plugin's own setting is written down.
  auto &on = app.config.extensions_enabled;
  auto &off = app.config.extensions_disabled;
  on.erase(std::remove(on.begin(), on.end(), name), on.end());
  off.erase(std::remove(off.begin(), off.end(), name), off.end());
  if (now != by_default) (now ? on : off).push_back(name);
  app.SaveConfig();
  return now;
}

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
          SetExtensionEnabled(*window.app, ext->name, !ext->is_enabled);
        }
      ui.End();
      ui.SetBorder(0, 0, 0, 0x444444FF);
    ui.End();

    ui.BeginColumn();
      ui.SetID(TempStringBuf::Fmt("extension_view_scroll_%s", editor.extension_name.c_str()).data);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.KeepScroll(); // where it was when its tab is shown again
      ui.SetInteractive(false); // scroll container must not steal hover from links
      ui.SetPadding(PAD, PAD);
      if (readme) {
        U64 key = std::hash<std::string>{}(editor.extension_name);
        if (!this->jump_slug.empty() && this->jump_page == editor.extension_name) {
          if (auto top = this->markdown.HeadingTop(ui, key, this->jump_slug)) {
            window.focus.GetOrCreate(ui.current->hash).scroll.y = -*top; // layout clamps it
          }
          this->jump_slug.clear();
        }
        MarkdownView::Options options;
        // "#section" is a heading on this page. A README's paths are its
        // extension's (`main.um`), or else from the app's folder
        // (`docs/UMKA_PLUGIN_API.md`).
        options.on_link = [this, &window, path = ext->path, page = editor.extension_name](const std::string &link) {
          if (link.size() > 1 && link[0] == '#') {
            this->jump_page = page;
            this->jump_slug = MdHeadingSlug(std::string_view(link).substr(1));
            return;
          }
          MarkdownView::OpenLink(window, link, {path, Paths::ResourceRoot()});
        };
        options.image_base = ext->path; // a README's images are in its extension's folder
        // Room for the scrollbar; long lines are hard to read, so not wider than MAX_W.
        F32 text_w = Math::Max(100.0f, Math::Min(MAX_W, width - 2 * PAD - 12));
        this->markdown.Put(window, ui, key, *readme, text_w, options);
      } else {
        ui.MediaText("font.ui", "This extension has no README.md.", 0x888888FF);
      }
    ui.End();
  ui.End();
}
