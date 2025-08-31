#include "TextEngine/TxtActionLog.hpp"
#include "Basics/Utf8.hpp"
#include "Doctor/Doctor.hpp"

static
BufferCurs TextEnd(BufferCurs cursor, std::string_view txt)
{
  while (txt.size() > 0) {
    int c = Utf8::Next(txt);
    if (c == '\n') {
      cursor.line++;
      cursor.column = 0;
    } else {
      cursor.column++;
    }
  }
  
  return cursor;
}

TxtActionLog::TxtActionLog()
{
  this->NewBatch();
}

void TxtActionLog::Do(TxtActionHandler handler, TxtAction action)
{
  if (this->actions.empty())
    this->NewBatch();

  this->actions.back().push_back(action);
  handler(action);
}

void TxtActionLog::Undo(TxtActionHandler handler)
{
  if (actions.empty())
    return;

  auto &last_batch = actions.back();
  for (I64 i=last_batch.size()-1; i>=0; --i) {
    handler(last_batch[i].Inverse());
  }

  actions.pop_back();
}

void TxtActionLog::NewBatch()
{
  if (!this->actions.empty() && this->actions.back().empty()) {
    return;
  }

  actions.push_back(std::vector<TxtAction>());
}

TxtAction TxtAction::Inverse() const
{
  switch (type) {
    case Type::INSERT:
      return TxtAction{Type::REMOVE, {range.from, TextEnd(range.to, txt)}, txt};
    case Type::REMOVE:
      return TxtAction{Type::INSERT, range, txt};
  }
  [[assume(false)]];
}