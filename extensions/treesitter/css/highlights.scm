(comment) @comment
(js_comment) @comment

; Selectors. Class/id names are matched inside their own selector node so a
; pseudo-class name (:hover) never also matches as a class.
(tag_name) @tag
(nesting_selector) @tag
(universal_selector) @tag
(class_selector (class_name) @function)
(id_selector (id_name) @function)
(pseudo_class_selector (class_name) @keyword)
(attribute_selector (attribute_name) @attribute)
(attribute_selector (plain_value) @string)

; Declarations
(block (declaration (property_name) @attribute))
(feature_name) @attribute
(function_name) @function
(keyframes_name) @function

(string_value) @string
(color_value) @constant
(integer_value) @constant
(float_value) @constant
(unit) @type

; At-rules and keywords
(at_keyword) @keyword
"@media" @keyword
"@import" @keyword
"@charset" @keyword
"@namespace" @keyword
"@supports" @keyword
"@keyframes" @keyword
(important) @keyword
(from) @keyword
(to) @keyword

[
  ","
  "."
  ":"
  "::"
  ";"
] @punctuation.delimiter

[
  "{"
  "}"
  "("
  ")"
] @punctuation.bracket
