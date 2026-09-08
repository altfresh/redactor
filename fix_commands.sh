#!/bin/bash
FILE="src/Redactor/RegisterBuiltinCommands.cpp"

# Fix remaining ctx.redactor to *ctx.window
sed -i 's/GetClaudeSelectionInfo(ctx\.redactor)/GetClaudeSelectionInfo(*ctx.window)/g' "$FILE"
sed -i 's/\.OpenNewQueryTab(ctx\.redactor)/.OpenNewQueryTab(*ctx.window)/g' "$FILE"
sed -i 's/\.ExecuteActiveEditorQuery(ctx\.redactor)/.ExecuteActiveEditorQuery(*ctx.window)/g' "$FILE"

# Fix ctx.window->hl to ctx.window->app->hl
sed -i 's/ctx\.window->hl/ctx.window->app->hl/g' "$FILE"

# Fix ctx.window->quit to ctx.window->app->quit  
sed -i 's/ctx\.window->quit/ctx.window->app->quit/g' "$FILE"

echo "Fixed RegisterBuiltinCommands.cpp"
