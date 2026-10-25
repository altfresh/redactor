#include "SqlExtension.hpp"
#include "SqliteHostApi.hpp"
#include <algorithm>
#include <cctype>
#include <unordered_set>

static const std::unordered_set<std::string> SQL_KEYWORDS = {
  "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET",
  "DELETE", "CREATE", "TABLE", "DROP", "ALTER", "ADD", "COLUMN", "INDEX",
  "VIEW", "TRIGGER", "JOIN", "LEFT", "RIGHT", "INNER", "OUTER", "CROSS",
  "NATURAL", "ON", "USING", "GROUP", "BY", "ORDER", "HAVING", "LIMIT",
  "OFFSET", "DISTINCT", "ALL", "UNION", "INTERSECT", "EXCEPT", "PRIMARY",
  "KEY", "NOT", "NULL", "DEFAULT", "AUTOINCREMENT", "UNIQUE", "CHECK",
  "FOREIGN", "REFERENCES", "CASCADE", "RESTRICT", "AND", "OR", "IN",
  "LIKE", "GLOB", "IS", "BETWEEN", "CASE", "WHEN", "THEN", "ELSE",
  "END", "AS", "ASC", "DESC", "PRAGMA", "BEGIN", "TRANSACTION", "COMMIT",
  "ROLLBACK", "SAVEPOINT", "RELEASE", "EXPLAIN", "QUERY", "PLAN", "WITH",
  "RECURSIVE", "VACUUM", "ATTACH", "DETACH", "DATABASE", "REPLACE", "INDEXED"
};

static const std::unordered_set<std::string> SQL_FUNCTIONS = {
  "COUNT", "SUM", "AVG", "MIN", "MAX", "COALESCE", "IFNULL", "NULLIF",
  "LENGTH", "LOWER", "UPPER", "SUBSTR", "TRIM", "LTRIM", "RTRIM", "REPLACE",
  "ROUND", "ABS", "RANDOM", "HEX", "UNHEX", "QUOTE", "TYPEOF", "TOTAL",
  "GROUP_CONCAT", "DATETIME", "DATE", "TIME", "STRFTIME", "JULIANDAY"
};

struct SqliteHostSchemaProvider : ISqlSchemaProvider {
  bool IsConnected() const override {
    return SqliteHostApi::HasOpenConnections();
  }
  std::vector<std::string> GetTableNames() const override {
    return SqliteHostApi::GetAllOpenTables();
  }
  std::vector<std::string> GetAllColumnNames() const override {
    return SqliteHostApi::GetAllOpenColumns();
  }
};

static SqliteHostSchemaProvider g_host_schema_provider;

SqlExtension::SqlExtension(ISqlSchemaProvider *provider)
  : schema_provider(provider ? provider : &g_host_schema_provider) {}

auto SqlExtension::CreateState(DocumentInfo &doc) -> Box<ExtensionState> {
  auto state = Box<SqlState>::Make();
  Reparse(*state, doc);
  return state;
}

void SqlExtension::OnBufferOpen(ExtensionState &state, DocumentInfo &doc) {
  Reparse(static_cast<SqlState &>(state), doc);
}

void SqlExtension::OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &/*edit*/) {
  Reparse(static_cast<SqlState &>(state), doc);
}

auto SqlExtension::GetHighlights(ExtensionState &state, DocumentInfo &/*doc*/) -> const std::vector<TextLine> & {
  return static_cast<SqlState &>(state).lines;
}

void SqlExtension::Reparse(SqlState &state, DocumentInfo &doc) {
  state.lines.clear();
  state.lines.resize(doc.buffer.lines.size());

  Rgba kw_color   = doc.hl.GetOr(doc.hl.Map("keyword"),  {0x569CD6FF}).color;
  Rgba fn_color   = doc.hl.GetOr(doc.hl.Map("function"), {0xDCDCAAFF}).color;
  Rgba str_color  = doc.hl.GetOr(doc.hl.Map("string"),   {0xCE9178FF}).color;
  Rgba num_color  = doc.hl.GetOr(doc.hl.Map("number"),   {0xB5CEA8FF}).color;
  Rgba cmt_color  = doc.hl.GetOr(doc.hl.Map("comment"),  {0x6A9955FF}).color;
  Rgba tbl_color  = doc.hl.GetOr(doc.hl.Map("type"),     {0x4EC9B0FF}).color;

  for (size_t l = 0; l < doc.buffer.lines.size(); l++) {
    const BufferLine &line = doc.buffer.lines[l];
    if (line.data.empty() || line.data.size() == 0) continue;

    TextLine &tline = state.lines[l];
    const char *data = line.data.c_str();
    size_t len = line.data.size();
    size_t i = 0;

    while (i < len) {
      // Skip whitespace
      if (std::isspace((unsigned char)data[i])) {
        i++;
        continue;
      }

      // SQL line comment: --
      if (i + 1 < len && data[i] == '-' && data[i + 1] == '-') {
        tline.segments.push_back({
          .range = {{(int)l, (int)i}, {(int)l, (int)len}},
          .color = cmt_color
        });
        break;
      }

      // String literal: '...' or "..."
      if (data[i] == '\'' || data[i] == '"') {
        char quote = data[i];
        size_t start = i++;
        while (i < len && data[i] != quote) {
          if (data[i] == '\\' && i + 1 < len) i++;
          i++;
        }
        if (i < len) i++; // consume closing quote
        tline.segments.push_back({
          .range = {{(int)l, (int)start}, {(int)l, (int)i}},
          .color = str_color
        });
        continue;
      }

      // Number literal
      if (std::isdigit((unsigned char)data[i])) {
        size_t start = i++;
        while (i < len && (std::isalnum((unsigned char)data[i]) || data[i] == '.')) {
          i++;
        }
        tline.segments.push_back({
          .range = {{(int)l, (int)start}, {(int)l, (int)i}},
          .color = num_color
        });
        continue;
      }

      // Identifier or Keyword
      if (std::isalpha((unsigned char)data[i]) || data[i] == '_') {
        size_t start = i++;
        while (i < len && (std::isalnum((unsigned char)data[i]) || data[i] == '_')) {
          i++;
        }
        std::string word(data + start, i - start);
        std::string upper_word = word;
        for (char &c : upper_word) c = (char)std::toupper((unsigned char)c);

        if (SQL_KEYWORDS.count(upper_word)) {
          tline.segments.push_back({
            .range = {{(int)l, (int)start}, {(int)l, (int)i}},
            .color = kw_color
          });
        } else if (SQL_FUNCTIONS.count(upper_word)) {
          tline.segments.push_back({
            .range = {{(int)l, (int)start}, {(int)l, (int)i}},
            .color = fn_color
          });
        } else if (schema_provider && schema_provider->IsConnected()) {
          // Check if table name
          bool is_table = false;
          for (const auto &tname : schema_provider->GetTableNames()) {
            if (tname == word) {
              is_table = true;
              break;
            }
          }
          if (is_table) {
            tline.segments.push_back({
              .range = {{(int)l, (int)start}, {(int)l, (int)i}},
              .color = tbl_color
            });
          }
        }
        continue;
      }

      i++;
    }
  }
}

auto SqlExtension::GetCompletions(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<std::string> {
  std::vector<std::string> completions = {
    "SELECT", "FROM", "WHERE", "INSERT INTO", "VALUES", "UPDATE", "SET", "DELETE FROM",
    "JOIN", "LEFT JOIN", "INNER JOIN", "CROSS JOIN", "ON",
    "GROUP BY", "ORDER BY", "HAVING", "LIMIT", "OFFSET", "DISTINCT",
    "CREATE TABLE", "DROP TABLE", "ALTER TABLE", "CREATE INDEX", "DROP INDEX",
    "PRIMARY KEY", "NOT NULL", "DEFAULT", "AUTOINCREMENT", "FOREIGN KEY", "REFERENCES",
    "AND", "OR", "NOT", "IN", "LIKE", "IS NULL", "IS NOT NULL", "BETWEEN",
    "COUNT(*)", "SUM()", "AVG()", "MIN()", "MAX()", "COALESCE()",
    "PRAGMA table_info", "PRAGMA foreign_key_list", "PRAGMA index_list",
    "BEGIN TRANSACTION", "COMMIT", "ROLLBACK"
  };

  if (schema_provider && schema_provider->IsConnected()) {
    // Add table and view names
    for (const auto &tname : schema_provider->GetTableNames()) {
      completions.push_back(tname);
    }
    // Add column names
    for (const auto &c : schema_provider->GetAllColumnNames()) {
      if (std::find(completions.begin(), completions.end(), c) == completions.end()) {
        completions.push_back(c);
      }
    }
  }

  return completions;
}
