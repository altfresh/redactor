#pragma once

#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "UI/Builder.hpp"
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <unordered_map>
#include <variant>

enum class WidgetKind {
  CONTAINER,
  ROW,
  COLUMN,
  BUTTON,
  TEXT,
  TEXT_INPUT,
  ICON,
  GAP,
  SPACER,
  MODAL,
  MARKDOWN
};

enum class UnitType {
  AUTO,
  PIXELS,
  PERCENT
};

struct Dimension {
  UnitType type = UnitType::AUTO;
  float value = 0.0f;

  static Dimension Auto() { return {UnitType::AUTO, 0.0f}; }
  static Dimension Px(float px) { return {UnitType::PIXELS, px}; }
  static Dimension Percent(float pct) { return {UnitType::PERCENT, pct}; }
};

struct WidgetStyle {
  Dimension width = Dimension::Auto();
  Dimension height = Dimension::Auto();
  float padding_x = 0.0f;
  float padding_y = 0.0f;
  float align_x = 0.0f;
  float align_y = 0.0f;
  Rgba background_color = 0x00000000;
  Rgba border_color = 0x00000000;
  Rgba text_color = 0xFFFFFFFF;
  std::string font = "font.ui";
  float font_size = 13.0f;
  bool interactive = true;
};

struct DeclarativeWidget;
using WidgetCallback = std::function<void(const std::string &id, const std::string &arg)>;

struct DeclarativeWidget {
  WidgetKind kind = WidgetKind::CONTAINER;
  std::string id;
  std::string text;
  std::string icon;
  std::string placeholder;
  std::string value;
  std::string image_base; // MARKDOWN: the folder its images' relative paths are in
  WidgetStyle style;

  std::vector<DeclarativeWidget> children;
  WidgetCallback on_click = nullptr;
  WidgetCallback on_change = nullptr;

  // Fluent API for Umka-like declarative construction
  static DeclarativeWidget Row(std::vector<DeclarativeWidget> children = {}, WidgetStyle style = {});
  static DeclarativeWidget Column(std::vector<DeclarativeWidget> children = {}, WidgetStyle style = {});
  static DeclarativeWidget Modal(const std::string &id, std::vector<DeclarativeWidget> children = {}, WidgetStyle style = {});
  static DeclarativeWidget Button(const std::string &id, const std::string &label, WidgetCallback on_click = nullptr, WidgetStyle style = {});
  static DeclarativeWidget Text(const std::string &content, Rgba color = 0xFFFFFFFF, const std::string &font = "font.ui");
  static DeclarativeWidget Markdown(const std::string &source, Rgba color = 0xDDDDDDFF);
  static DeclarativeWidget TextInput(const std::string &id, const std::string &placeholder = "", const std::string &val = "", WidgetCallback on_change = nullptr);
  static DeclarativeWidget Icon(const std::string &name, Rgba color = 0xFFFFFFFF, float size = 16.0f);
  static DeclarativeWidget Gap(float width, float height);
  static DeclarativeWidget Spacer(float flex = 1.0f);
};

#include "UI/TextInput.hpp"
#include <unordered_set>

struct DeclarativeUiState {
  std::unordered_map<std::string, TextInput> text_inputs;
  std::unordered_set<std::string> initialized_inputs;
  std::string focused_input_id;
  std::unordered_set<std::string> rendered_inputs; // by the last Render
  std::unordered_map<std::string, std::string> reported_values; // last text passed to on_change
  std::function<void(const std::string &id)> on_submit = nullptr;

  TextInput *GetTextInput(const std::string &id);
  const TextInput *GetTextInput(const std::string &id) const;
  bool HasFocus() const;
  std::string GetText(const std::string &id) const;
  void SetText(const std::string &id, const std::string &text);
  bool HandleEvent(SDL_Event &event);
  void Clear();
};

class DeclarativeUiRenderer {
public:
  static constexpr int MAX_NESTING_DEPTH = 64;
  // Renders a whole tree; a focused input missing from it loses focus.
  static void Render(UiBuilder &ui, const DeclarativeWidget &widget, DeclarativeUiState *state = nullptr, int depth = 0);
  static void RenderWidget(UiBuilder &ui, const DeclarativeWidget &widget, DeclarativeUiState *state, int depth);

  // Parse Umka / DSL markup into DeclarativeWidget tree
  static DeclarativeWidget ParseDSL(const std::string &dsl_script);
};

