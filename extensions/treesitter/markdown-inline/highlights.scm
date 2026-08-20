;; Rich Markdown inline highlights for tree-sitter-markdown-inline

;; Inline code spans — distinct color
[
  (code_span)
] @text.literal

;; Emphasis delimiters (* _ etc.) — dimmed
[
  (emphasis_delimiter)
  (code_span_delimiter)
] @punctuation.delimiter

;; *italic* / _italic_ — colored
(emphasis) @text.emphasis

;; **bold** / __bold__ — bright
(strong_emphasis) @text.strong

;; [link text] URL
[
  (link_destination)
  (uri_autolink)
] @text.uri

;; [link text] — styled
[
  (link_label)
  (link_text)
  (image_description)
] @text.reference

;; Backslash escapes
[
  (backslash_escape)
  (hard_line_break)
] @string.escape

;; Link/image punctuation — dimmed
(image          ["!" "[" "]" "(" ")"] @punctuation.delimiter)
(inline_link    ["["  "]" "(" ")"]    @punctuation.delimiter)
(shortcut_link  ["["  "]"]            @punctuation.delimiter)
