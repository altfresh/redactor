#include "TextEngine/TxtActionLog.hpp"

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
  for (auto &action : last_batch)
    handler(action.Inverse());

  actions.pop_back();
}

void TxtActionLog::NewBatch()
{
  actions.push_back(std::vector<TxtAction>());
}

TxtAction TxtAction::Inverse() const
{
  switch (type)
  {
    case Type::INSERT:
      return TxtAction{Type::REMOVE, range, txt};
    case Type::REMOVE:
      return TxtAction{Type::INSERT, range, txt};
  }
}