; CSS constructs, as in ../css/highlights.scm
(comment) @comment
(js_comment) @comment

(tag_name) @tag
(nesting_selector) @tag
(universal_selector) @tag
(class_selector (class_name) @function)
(id_selector (id_name) @function)
(placeholder) @function
(pseudo_class_selector (class_name) @keyword)
(attribute_selector (attribute_name) @attribute)
(attribute_selector (plain_value) @string)

; Properties live in blocks; a top-level declaration can only be a $variable.
(block (declaration (property_name) @attribute))
(stylesheet (declaration (property_name) @variable))
(feature_name) @attribute
(function_name) @function
(keyframes_name) @function

(string_value) @string
(color_value) @constant
(integer_value) @constant
(float_value) @constant
(unit) @type

(at_keyword) @keyword
(important) @keyword
(from) @keyword
(to) @keyword

; SCSS: variables, mixins, functions and control flow
(variable) @variable
(mixin_statement name: (identifier) @function)
(function_statement name: (identifier) @function)
(include_statement (identifier) @function)

[
  "@at-root"
  "@charset"
  "@debug"
  "@each"
  "@else"
  "@error"
  "@extend"
  "@for"
  "@forward"
  "@function"
  "@if"
  "@import"
  "@include"
  "@keyframes"
  "@media"
  "@mixin"
  "@namespace"
  "@return"
  "@supports"
  "@use"
  "@warn"
  "@while"
  "through"
  "in"
] @keyword

"#{" @punctuation.special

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
