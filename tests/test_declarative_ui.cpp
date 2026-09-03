#include "test_common.hpp"
#include "UI/DeclarativeUi.hpp"
#include <cassert>
#include <string>

void test_declarative_widget_tree_construction()
{
  bool clicked = false;
  std::string clicked_id;

  auto modal = DeclarativeWidget::Modal("test_modal", {
    DeclarativeWidget::Row({
      DeclarativeWidget::Icon("sparkle", 0x7AA2F7FF, 16.0f),
      DeclarativeWidget::Text("AI Assistant", 0xC0CAF5FF, "font.ui")
    }),
    DeclarativeWidget::Gap(0, 12),
    DeclarativeWidget::TextInput("prompt_box", "Type instructions...", "Optimize loop"),
    DeclarativeWidget::Gap(0, 16),
    DeclarativeWidget::Row({
      DeclarativeWidget::Spacer(1.0f),
      DeclarativeWidget::Button("btn_cancel", "Cancel", [&](const std::string &id, const std::string &) {
        clicked = true;
        clicked_id = id;
      }),
      DeclarativeWidget::Button("btn_apply", "Apply Changes", [&](const std::string &id, const std::string &) {
        clicked = true;
        clicked_id = id;
      })
    })
  });

  assert(modal.kind == WidgetKind::MODAL);
  assert(modal.id == "test_modal");
  assert(modal.children.size() == 5);

  // Trigger button callback directly to verify closure capture
  const auto &btn = modal.children[4].children[2];
  assert(btn.kind == WidgetKind::BUTTON);
  assert(btn.id == "btn_apply");
  btn.on_click(btn.id, btn.text);

  assert(clicked);
  assert(clicked_id == "btn_apply");
}
REGISTER_TEST(test_declarative_widget_tree_construction);

void test_declarative_dsl_parsing()
{
  std::string script =
    "# Sample Declarative UI Script\n"
    "Text(\"Welcome to Redactor\")\n"
    "Gap(0, 10)\n"
    "Button(\"Open File\")\n"
    "Button(\"Quick Start\")\n";

  auto ast = DeclarativeUiRenderer::ParseDSL(script);
  assert(ast.kind == WidgetKind::COLUMN);
  assert(ast.children.size() == 4);

  assert(ast.children[0].kind == WidgetKind::TEXT);
  assert(ast.children[0].text == "Welcome to Redactor");

  assert(ast.children[1].kind == WidgetKind::GAP);

  assert(ast.children[2].kind == WidgetKind::BUTTON);
  assert(ast.children[2].text == "Open File");

  assert(ast.children[3].kind == WidgetKind::BUTTON);
  assert(ast.children[3].text == "Quick Start");
}
REGISTER_TEST(test_declarative_dsl_parsing);
