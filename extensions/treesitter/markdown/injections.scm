; Which parts of a markdown file another language highlights. The language is named
; by (#set! injection.language "...") and matches a `name` in the language table
; (src/Ext/Treesitter.cpp).

; The block grammar leaves the text of paragraphs and headings as
; `inline` nodes; `code`, *emphasis*, **strong** and links are the inline grammar's.
((inline) @injection.content
  (#set! injection.language "markdown-inline"))
