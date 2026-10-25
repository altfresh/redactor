# SQLite Extension for Redactor

Full-featured database explorer, SQL query runner, schema introspection, and TableView visualizer for SQLite databases in Redactor.

## Features

- **Database Explorer Panel**: Interactive sidebar panel displaying connected database status, objects (tables & views), columns, primary keys, not-null constraints, and default values.
- **Auto-Discovery & Recents**: Automatically scans the workspace for `.db`, `.sqlite`, and `.sqlite3` files. Keeps track of recently accessed databases across sessions via `storage.um`.
- **Query Execution (`Ctrl+Enter`)**:
  - Run queries directly from active editor scratchpads or selections.
  - Automatically formats tabular results (SELECT, PRAGMA) into RFC-4180 CSV and opens them in Redactor's native `TableView` tab with sorting, search, column resizing, and pagination.
  - Supports DDL/DML statements (`CREATE`, `INSERT`, `UPDATE`, `DELETE`) with rows-affected reporting.
- **Quick Table Actions**:
  - Click any table to immediately query the top 1000 rows.
  - Quick action buttons: `Select 100`, `Schema` (PRAGMA inspection), `DDL` (extract table creation schema into an editor), and `Count` (live row count).
- **Persistent Query History**:
  - Automatically records executed queries with row counts and status (success/failure).
  - Quick re-run button (`▶`) and scratchpad loading button.
  - Persistent across Redactor sessions via extension storage.

## Commands

- `SQLite: Open Database...` (`sqlite.openDatabase`): QuickPick picker to connect to discovered or recent databases.
- `SQLite: New SQL Query Editor` (`sqlite.newQuery`): Opens a query scratchpad buffer.
- `SQLite: Execute Active Query` (`sqlite.runQuery`, shortcut `Ctrl+Enter`): Runs selected SQL or the current buffer query.
- `SQLite: Refresh Schema` (`sqlite.refresh`): Introspects database objects and refreshes the explorer.
- `SQLite: Disconnect Database` (`sqlite.disconnect`): Closes the active database connection.

## Permissions

- `sqlite`: Database connection and query execution.
- `storage`: Persistence for recent databases and query history.
