; Keys and values are matched structurally so a key never also matches as a
; plain string.
(pair key: (string) @attribute)

(pair value: (string) @string)
(array (string) @string)
(document (string) @string)

(escape_sequence) @string.escape

(number) @constant

[
  (null)
  (true)
  (false)
] @keyword

(comment) @comment

[
  "{"
  "}"
  "["
  "]"
] @punctuation.bracket

[
  ","
  ":"
] @punctuation.delimiter
