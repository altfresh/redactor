#include "SearchView.hpp"
#include <cstring>
#include <cstdio>
#include <cctype>
#include <algorithm>

static std::string ToLower(std::string_view str) {
  std::string result(str);
  for (char &c : result) {
    c = (char)std::tolower((unsigned char)c);
  }
  return result;
}

void SearchView::SearchInBuffer(Buffer &buffer)
{
  results.clear();
  if (query_input.buf.empty()) return;

  std::string lower_query = ToLower(query_input.buf);
  UZ query_len = query_input.buf.size();

  for (UZ i = 0; i < buffer.lines.size(); i++) {
    BufferLine &line = buffer.lines[i];
    UZ haystack_len = line.data.size();
    if (query_len > haystack_len) continue;

    std::string line_text(line.data, 0, line.data.size());
    std::string lower_line = ToLower(line_text);

    size_t pos = lower_line.find(lower_query);
    if (pos != std::string::npos) {
      results.push_back(SearchResult{
        "",
        (int)(i + 1),
        (int)pos,
        line_text,
      });
    }
  }
}

void SearchView::SearchInPath()
{
  results.clear();
  if (query_input.buf.empty() || path_input.buf.empty()) return;

  // Build grep command - escape query for shell
  std::string escaped_query;
  for (char c : query_input.buf) {
    if (c == '\\' || c == '"' || c == '$' || c == '`') {
      escaped_query += '\\';
    }
    escaped_query += c;
  }

  char cmd[2048];
  snprintf(cmd, sizeof(cmd), "grep -rnIi --exclude-dir='.git' --exclude-dir='build*' \"%s\" \"%s\" 2>/dev/null",
           escaped_query.c_str(), path_input.buf.c_str());

  FILE *pipe = popen(cmd, "r");
  if (!pipe) return;

  std::string lower_query = ToLower(query_input.buf);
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

    std::string lower_text = ToLower(text);
    size_t pos = lower_text.find(lower_query);
    int col = (pos != std::string::npos) ? (int)pos : 0;

    results.push_back(SearchResult{file, line_num, col, text});
    count++;
  }

  pclose(pipe);
}

void SearchView::Execute(Buffer *buffer)
{
  if (!path_input.buf.empty()) {
    SearchInPath();
  } else if (buffer) {
    SearchInBuffer(*buffer);
  }
  selected_result = -1;
}

void SearchView::ExecuteSemantic(const ContextRetriever &retriever)
{
  results.clear();
  semantic_results.clear();
  if (query_input.buf.empty()) return;

  semantic_results = retriever.QueryHybrid(query_input.buf, 25, 0.6);
  for (const auto &sc : semantic_results) {
    // Extract first meaningful line
    std::string preview = sc.chunk.content;
    size_t first_non_empty = 0;
    while (first_non_empty < preview.size() && (preview[first_non_empty] == '\n' || preview[first_non_empty] == ' ')) {
      first_non_empty++;
    }
    size_t nl = preview.find('\n', first_non_empty);
    std::string line_snippet = (nl != std::string::npos) ? preview.substr(first_non_empty, nl - first_non_empty) : preview.substr(first_non_empty);
    if (line_snippet.size() > 80) {
      line_snippet = line_snippet.substr(0, 77) + "...";
    }

    int match_pct = std::min(99, std::max(10, (int)(sc.score * 100.0)));
    std::string display = "[" + std::to_string(match_pct) + "%] " + line_snippet;

    results.push_back(SearchResult{
      sc.chunk.file_path,
      sc.chunk.start_line,
      0,
      display
    });
  }
  selected_result = -1;
}

