#pragma once

#include "TextEngine/Buffer.hpp"
#include <functional>
#include <vector>

struct TxtAction
{
  enum class Type
  {
    INSERT,
    REMOVE,
  };

  Type type;
  BufferRange range;
  std::string txt;

  TxtAction Inverse() const;
};

using TxtActionHandler = std::function<void(TxtAction action)>;

struct TxtActionLog
{
  std::vector<std::vector<TxtAction>> actions;

  TxtActionLog();

  void Do(TxtActionHandler handler, TxtAction action);

  // Undo Last bucket
  void Undo(TxtActionHandler handler);
  
  void NewBatch();
};