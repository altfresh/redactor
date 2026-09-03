#include "DeclarativeUi.hpp"
#include <sstream>
#include <cctype>

DeclarativeWidget DeclarativeWidget::Row(std::vector<DeclarativeWidget> children, WidgetStyle style)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::ROW;
  w.children = std::move(children);
  w.style = style;
  return w;
}

DeclarativeWidget DeclarativeWidget::Column(std::vector<DeclarativeWidget> children, WidgetStyle style)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::COLUMN;
  w.children = std::move(children);
  w.style = style;
  return w;
}

DeclarativeWidget DeclarativeWidget::Modal(const std::string &id, std::vector<DeclarativeWidget> children, WidgetStyle style)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::MODAL;
  w.id = id;
  w.children = std::move(children);
  w.style = style;
  return w;
}

DeclarativeWidget DeclarativeWidget::Button(const std::string &id, const std::string &label, WidgetCallback on_click, WidgetStyle style)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::BUTTON;
  w.id = id;
  w.text = label;
  w.on_click = on_click;
  w.style = style;
  return w;
}

DeclarativeWidget DeclarativeWidget::Text(const std::string &content, Rgba color, const std::string &font)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::TEXT;
  w.text = content;
  w.style.text_color = color;
  w.style.font = font;
  return w;
}

DeclarativeWidget DeclarativeWidget::TextInput(const std::string &id, const std::string &placeholder, const std::string &val, WidgetCallback on_change)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::TEXT_INPUT;
  w.id = id;
  w.placeholder = placeholder;
  w.value = val;
  w.on_change = on_change;
  return w;
}

DeclarativeWidget DeclarativeWidget::Icon(const std::string &name, Rgba color, float size)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::ICON;
  w.icon = name;
  w.style.text_color = color;
  w.style.font_size = size;
  return w;
}

DeclarativeWidget DeclarativeWidget::Gap(float width, float height)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::GAP;
  w.style.width = Dimension::Px(width);
  w.style.height = Dimension::Px(height);
  return w;
}

DeclarativeWidget DeclarativeWidget::Spacer(float flex)
{
  DeclarativeWidget w;
  w.kind = WidgetKind::SPACER;
  w.style.width = Dimension::Percent(flex);
  w.style.height = Dimension::Percent(flex);
  return w;
}

static UiDimension ToUiDim(UiBuilder &ui, const Dimension &d)
{
  switch (d.type) {
    case UnitType::PIXELS:  return ui.DimPx(d.value);
    case UnitType::PERCENT: return ui.DimProp(d.value);
    case UnitType::AUTO:
    default:                return ui.DimAuto();
  }
}

void DeclarativeUiRenderer::Render(UiBuilder &ui, const DeclarativeWidget &w, std::unordered_map<std::string, std::string> *state)
{
  switch (w.kind) {
    case WidgetKind::ROW: {
      ui.BeginRow();
      if (!w.id.empty()) ui.SetID(w.id);
      ui.SetDims(ToUiDim(ui, w.style.width), ToUiDim(ui, w.style.height));
      ui.SetPadding(w.style.padding_x, w.style.padding_y);
      ui.SetAlign(w.style.align_x, w.style.align_y);
      if (w.style.background_color != 0) ui.SetColor(w.style.background_color);
      if (w.style.border_color != 0) ui.SetBorder(w.style.border_color);

      for (const auto &child : w.children) {
        Render(ui, child, state);
      }
      ui.End();
      break;
    }

    case WidgetKind::COLUMN:
    case WidgetKind::MODAL: {
      ui.BeginColumn();
      if (!w.id.empty()) ui.SetID(w.id);
      ui.SetDims(ToUiDim(ui, w.style.width), ToUiDim(ui, w.style.height));
      ui.SetPadding(w.style.padding_x, w.style.padding_y);
      ui.SetAlign(w.style.align_x, w.style.align_y);
      if (w.style.background_color != 0) ui.SetColor(w.style.background_color);
      if (w.style.border_color != 0) ui.SetBorder(w.style.border_color);

      for (const auto &child : w.children) {
        Render(ui, child, state);
      }
      ui.End();
      break;
    }

    case WidgetKind::BUTTON: {
      ui.BeginRow();
      if (!w.id.empty()) ui.SetID(w.id);
      ui.SetPointerCursor();
      ui.SetInteractive(true);
      ui.SetPadding(w.style.padding_x > 0 ? w.style.padding_x : 8.0f,
                    w.style.padding_y > 0 ? w.style.padding_y : 4.0f);
      ui.SetDims(ToUiDim(ui, w.style.width), ToUiDim(ui, w.style.height));

      Rgba bg = w.style.background_color != 0 ? w.style.background_color : 0x24283bFF;
      if (ui.IsHovered()) {
        bg = (bg & 0xFFFFFF00) | std::min(255, (int)(bg & 0xFF) + 30);
      }
      ui.SetColor(bg);
      if (w.style.border_color != 0) ui.SetBorder(w.style.border_color);

      if (ui.IsClicked() && w.on_click) {
        w.on_click(w.id, w.text);
      }

      std::string font_name = w.style.font.empty() ? "font.ui" : w.style.font;
      ui.MediaText(font_name, w.text, w.style.text_color);
      ui.End();
      break;
    }

    case WidgetKind::TEXT: {
      std::string font_name = w.style.font.empty() ? "font.ui" : w.style.font;
      ui.MediaText(font_name, w.text, w.style.text_color);
      break;
    }

    case WidgetKind::ICON: {
      ui.MediaImage(w.icon, w.style.font_size, w.style.text_color);
      break;
    }

    case WidgetKind::GAP: {
      ui.InsertGap(w.style.width.value, w.style.height.value);
      break;
    }

    case WidgetKind::SPACER: {
      ui.Spring(w.style.width.value > 0 ? w.style.width.value : 1.0f);
      break;
    }

    case WidgetKind::TEXT_INPUT: {
      ui.BeginRow();
      if (!w.id.empty()) ui.SetID(w.id);
      ui.SetInteractive(true);
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      ui.SetColor(0x1a1b26FF);
      ui.SetBorder(0x3b4261FF);
      std::string display_text = w.value.empty() ? w.placeholder : w.value;
      Rgba text_col = w.value.empty() ? 0x787c99FF : 0xc0caf5FF;
      ui.MediaText("font.ui", display_text, text_col);
      ui.End();
      break;
    }

    case WidgetKind::CONTAINER:
    default: {
      ui.BeginColumn();
      for (const auto &child : w.children) {
        Render(ui, child, state);
      }
      ui.End();
      break;
    }
  }
}

DeclarativeWidget DeclarativeUiRenderer::ParseDSL(const std::string &dsl_script)
{
  // Basic recursive-descent / line tokenizer for declarative UI scripts
  std::istringstream stream(dsl_script);
  std::string line;

  DeclarativeWidget root = DeclarativeWidget::Column();

  while (std::getline(stream, line)) {
    // Strip comments and whitespace
    size_t comment_pos = line.find('#');
    if (comment_pos != std::string::npos) line = line.substr(0, comment_pos);
    size_t first_non_ws = line.find_first_not_of(" \t\r\n");
    if (first_non_ws == std::string::npos) continue;

    std::string trimmed = line.substr(first_non_ws);
    if (trimmed.rfind("Text:", 0) == 0 || trimmed.rfind("Text(", 0) == 0) {
      size_t quote_start = trimmed.find('"');
      size_t quote_end = trimmed.rfind('"');
      if (quote_start != std::string::npos && quote_end > quote_start) {
        std::string content = trimmed.substr(quote_start + 1, quote_end - quote_start - 1);
        root.children.push_back(DeclarativeWidget::Text(content));
      }
    } else if (trimmed.rfind("Button:", 0) == 0 || trimmed.rfind("Button(", 0) == 0) {
      size_t quote_start = trimmed.find('"');
      size_t quote_end = trimmed.rfind('"');
      if (quote_start != std::string::npos && quote_end > quote_start) {
        std::string label = trimmed.substr(quote_start + 1, quote_end - quote_start - 1);
        root.children.push_back(DeclarativeWidget::Button("btn_" + label, label));
      }
    } else if (trimmed.rfind("Gap(", 0) == 0) {
      root.children.push_back(DeclarativeWidget::Gap(0, 10));
    }
  }

  return root;
}
