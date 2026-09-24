#include "CmdBuf.hpp"
#include <cstring>
#include <stdexcept>

#define ITEM_CMD 1
#define ITEM_STR 2
#define ITEM_INT 3

auto _PutU8(CmdBuf& buf, U8 value)
{
  buf.data.push_back(value);
}

auto _PutI64(CmdBuf& buf, I64 value)
{
  buf.data.resize(buf.data.size() + sizeof(I64));
  memcpy(&buf.data[buf.data.size() - sizeof(I64)], &value, sizeof(I64));
}

auto CmdBuf::Flush() -> std::vector<U8>
{
  std::vector<U8> new_data;
  std::swap(new_data, data);
  return new_data;
}

auto CmdBuf::PutCmd(std::string_view cmd) -> void
{
  _PutI64(*this, ITEM_CMD);
  _PutI64(*this, cmd.size());
  for (auto c : cmd)
    _PutU8(*this, c);
}

auto CmdBuf::PutStr(std::string_view str) -> void
{
  _PutI64(*this, ITEM_STR);
  _PutI64(*this, str.size());
  for (auto c : str)
    _PutU8(*this, c);
}

auto CmdBuf::PutInt(I64 value) -> void
{
  _PutI64(*this, ITEM_INT);
  _PutI64(*this, value);
}

auto _ReadU8(CmdBufRead& buf)
{
  if (buf.offset + sizeof(U8) > buf.data.size())
    throw std::runtime_error("Buffer underflow");
  U8 value = buf.data[buf.offset];
  buf.offset += sizeof(U8);
  return value;
}

auto _ReadI64(CmdBufRead& buf)
{
  if (buf.offset + sizeof(I64) > buf.data.size())
    throw std::runtime_error("Buffer underflow");
  I64 value;
  memcpy(&value, &buf.data[buf.offset], sizeof(I64));
  buf.offset += sizeof(I64);
  return value;
}

CmdBufRead::CmdBufRead(CmdBuf& buf)
{
  this->data = buf.Flush();
  this->offset = 0;
}

auto CmdBufRead::HasCmd() -> bool
{
  return offset < (I64)data.size();
}

auto CmdBufRead::GetCmd() -> std::string_view
{
  auto type = _ReadI64(*this);
  if (type != ITEM_CMD)
    throw std::runtime_error("Invalid command");
  auto size = _ReadI64(*this);
  if (size < 0 || offset + (UZ)size > data.size())
    throw std::runtime_error("Command size out of bounds");
  std::string_view cmd(reinterpret_cast<const char*>(&data[offset]), size);
  offset += size;
  return cmd;
}

auto CmdBufRead::GetStr() -> std::string_view
{
  auto type = _ReadI64(*this);
  if (type != ITEM_STR)
    throw std::runtime_error("Invalid string");
  auto size = _ReadI64(*this);
  if (size < 0 || offset + (UZ)size > data.size())
    throw std::runtime_error("String size out of bounds");
  std::string_view str(reinterpret_cast<const char*>(&data[offset]), size);
  offset += size;
  return str;
}

auto CmdBufRead::GetInt() -> I64
{
  auto type = _ReadI64(*this);
  if (type != ITEM_INT)
    throw std::runtime_error("Invalid integer");
  auto value = _ReadI64(*this);
  return value;
}
