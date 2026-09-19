import sys
content = open("src/TextEngine/Editor.cpp").read()
target = """      // 3. Quotes
      if (ch == '"' || ch == '\\'' || ch == '`') {
        _EdStage(*this);
        if (has_selection) {
          BufferRange sel = { cursor_b, cursor_a };
          if (sel.from > sel.to) std::swap(sel.from, sel.to);
          std::string sel_text = buffer.GetRange(sel);
          std::string wrapped = std::string(1, ch) + sel_text + ch;
          Insert(wrapped);
        } else {
          std::string pair = std::string(2, ch);
          Insert(pair);
          MoveCursor(-1, 0);
          cursor_b = cursor_a;
        }
        return true;
      }"""

replacement = """      // 3. Quotes
      if (ch == '"' || ch == '\\'' || ch == '`') {
        if (ch == '\\'' && (!this->extension || this->is_markdown)) {
          // Do not auto-close apostrophes in text files
        } else {
          _EdStage(*this);
          if (has_selection) {
            BufferRange sel = { cursor_b, cursor_a };
            if (sel.from > sel.to) std::swap(sel.from, sel.to);
            std::string sel_text = buffer.GetRange(sel);
            std::string wrapped = std::string(1, ch) + sel_text + ch;
            Insert(wrapped);
          } else {
            std::string pair = std::string(2, ch);
            Insert(pair);
            MoveCursor(-1, 0);
            cursor_b = cursor_a;
          }
          return true;
        }
      }"""

if target in content:
    content = content.replace(target, replacement)
    open("src/TextEngine/Editor.cpp", "w").write(content)
    print("Replaced successfully")
else:
    print("Target not found")
