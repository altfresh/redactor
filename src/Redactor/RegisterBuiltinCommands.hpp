#pragma once

struct RedactorApp;
struct Redactor;

void RegisterBuiltinCommands(RedactorApp &app);

// Temporary wrapper for old Redactor during transition
inline void RegisterBuiltinCommands(Redactor &) {
  // Old Redactor is deprecated - commands are registered in RedactorApp
}
