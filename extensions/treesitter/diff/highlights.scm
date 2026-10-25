; tree-sitter-grammars/tree-sitter-diff's query, with the captures renamed to the
; scopes the themes color. Added and removed lines (and the --- / +++ file headers)
; are diff.plus / diff.minus; a changed line in a "normal" diff is diff.delta.
(comment) @comment

[
  (addition)
  (new_file)
] @diff.plus

[
  (deletion)
  (old_file)
] @diff.minus

(change) @diff.delta

(commit) @constant

(location) @attribute

(command
  "diff" @function
  (argument) @variable)

(filename) @string

(special) @string

"\\" @punctuation.special

(mode) @number

[
  ".."
  "+"
  "++"
  "+++"
  "++++"
  ">"
  "-"
  "--"
  "---"
  "----"
  "<"
  "!"
] @punctuation.special

[
  (binary_change)
  (similarity)
  (dissimilarity)
  (file_change)
] @keyword

(index
  "index" @keyword)

(similarity
  (score) @number
  "%" @number)

(dissimilarity
  (score) @number
  "%" @number)

(binary_patch
  [
    "GIT"
    "binary"
    "patch"
  ] @keyword)

(binary_hunk
  [
    "literal"
    "delta"
  ] @keyword
  (size) @number)
