#ifndef RED_PARSE_MARKDOWN_H
#define RED_PARSE_MARKDOWN_H

#include "redactor/buffer.hpp"
#include "redactor/textcmd.hpp"

text_cmd_list_t markdown_parse(struct buffer *buffer);

#endif

