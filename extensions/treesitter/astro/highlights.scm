; The template part is highlighted like HTML. The frontmatter and the
; script/style blocks are TypeScript/CSS in Astro; there is no language
; injection yet, so they keep the default text color.
(tag_name) @tag
(erroneous_end_tag_name) @tag.error
(doctype) @constant
(attribute_name) @attribute
(attribute_value) @string
(comment) @comment

[
  "<"
  ">"
  "</"
  "/>"
  "<!"
] @punctuation.bracket

; Frontmatter fences and {expression} braces
"---" @punctuation.special

[
  "{"
  "}"
] @punctuation.special
