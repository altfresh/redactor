; Table headers: [a.b] and [[a.b]]
(table (bare_key) @type)
(table (dotted_key (bare_key) @type))
(table (quoted_key) @string)
(table_array_element (bare_key) @type)
(table_array_element (dotted_key (bare_key) @type))
(table_array_element (quoted_key) @string)

; Keys
(pair (bare_key) @attribute)
(pair (quoted_key) @attribute)
(pair (dotted_key (bare_key) @attribute))
(pair (dotted_key (quoted_key) @attribute))

; Values
(string) @string
(escape_sequence) @string.escape

[
  (integer)
  (float)
  (offset_date_time)
  (local_date_time)
  (local_date)
  (local_time)
] @constant

(boolean) @keyword

(comment) @comment

[
  "."
  ","
  "="
] @punctuation.delimiter

[
  "["
  "]"
  "[["
  "]]"
  "{"
  "}"
] @punctuation.bracket
