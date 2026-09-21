; Which parts of an Astro file another language highlights. The language is named
; either by (#set! injection.language "...") or by an @injection.language capture,
; and matches a `name` in the language table (src/Ext/Treesitter.cpp).

; TypeScript in the frontmatter fences and in <script> tags
((frontmatter_js_block) @injection.content
  (#set! injection.language "typescript"))

(script_element
  (raw_text) @injection.content
  (#set! injection.language "typescript"))

; CSS in <style> tags...
(style_element
  (raw_text) @injection.content
  (#set! injection.language "css"))

; ...or whatever <style lang="..."> names (lang="scss", or unquoted lang=scss).
; A language named by a capture wins over the fixed one above; one that isn't in
; the table is ignored, which leaves the CSS default.
(style_element
  (start_tag
    (attribute
      (attribute_name) @_attribute
      [(quoted_attribute_value (attribute_value) @injection.language)
       (attribute_value) @injection.language]))
  (raw_text) @injection.content
  (#eq? @_attribute "lang"))
