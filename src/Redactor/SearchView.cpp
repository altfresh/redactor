#include "SearchView.hpp"
#include <cstring>
#include <cstdio>

void SearchView::SearchInBuffer(Buffer &buffer)
{
  results.clear();
  if (query.empty()) return;

  for (UZ i = 0; i < buffer.line_count; i++) {
    BufferLine &line = buffer.lines[i];
    const char *haystack = line.data;
    UZ haystack_len = line.size;
    UZ query_len = query.size();

    if (query_len > haystack_len) continue;

    for (UZ j = 0; j <= haystack_len - query_len; j++) {
      if (memcmp(haystack + j, query.c_str(), query_len) == 0) {
        std::string line_text(line.data, line.size);
        results.push_back(SearchResult{
          "",
          (int)(i + 1),
          (int)j,
          line_text,
        });
        break; // one match per line
      }
    }
  }
}

void SearchView::SearchInPath()
{
  results.clear();
  if (query.empty() || path.empty()) return;

  // Build grep command - escape query for shell
  std::string escaped_query;
  for (char c : query) {
    if (c == '\\' || c == '"' || c == '$' || c == '`') {
      escaped_query += '\\';
    }
    escaped_query += c;
  }

  char cmd[2048];
  snprintf(cmd, sizeof(cmd), "grep -rnI --exclude-dir='.git' --exclude-dir='build*' \"%s\" \"%s\" 2>/dev/null",
           escaped_query.c_str(), path.c_str());

  FILE *pipe = popen(cmd, "r");
  if (!pipe) return;

  char line_buf[4096];
  int count = 0;
  while (fgets(line_buf, sizeof(line_buf), pipe) && count < 500) {
    // Format: file:line:text
    char *first_colon = strchr(line_buf, ':');
    if (!first_colon) continue;

    char *second_colon = strchr(first_colon + 1, ':');
    if (!second_colon) continue;

    std::string file(line_buf, first_colon - line_buf);
    std::string line_num_str(first_colon + 1, second_colon - first_colon - 1);
    int line_num = atoi(line_num_str.c_str());

    // Remove trailing newline
    char *text_start = second_colon + 1;
    UZ text_len = strlen(text_start);
    if (text_len > 0 && text_start[text_len - 1] == '\n') {
      text_len--;
    }
    std::string text(text_start, text_len);

    results.push_back(SearchResult{file, line_num, 0, text});
    count++;
  }

  pclose(pipe);
}

void SearchView::Execute(Buffer *buffer)
{
  if (!path.empty()) {
    SearchInPath();
  } else if (buffer) {
    SearchInBuffer(*buffer);
  }
  selected_result = -1;
}
