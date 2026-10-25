#include "JsonWriter.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"

static inline
auto CJsonObjectToStringForDiagnostics(cJSON *object) -> std::string
{
  if (object == nullptr) {
    return "nullptr";
  }
  return JsonPrint(object, true).value_or("");
}

static inline
auto JsonWriterError(JsonWriter &writer, const std::string &msg) -> void
{
  Doctor::Fatal("JsonWriter: %s (context: %s)", msg.c_str(), writer.ToString().c_str());
}

static inline
auto PushCurrentObject(JsonWriter &writer, cJSON *object) -> void
{
  if (cJSON_IsObject(object) || cJSON_IsArray(object)) {
    writer.stack.push_back(object);
  }
}

static inline
auto PopCurrentObject(JsonWriter &writer) -> void
{
  if (writer.stack.empty()) {
    JsonWriterError(writer, "Stack is empty, cannot pop current object");
  }
  writer.stack.pop_back();
}

static inline
auto GetCurrentObject(JsonWriter &writer) -> cJSON*
{
  if (writer.stack.empty()) {
    JsonWriterError(writer, "Stack is empty, no current object");
  }
  return writer.stack.back();
}

static inline
auto AddObject(JsonWriter &writer, cJSON *object)
{
  if (writer.root == nullptr) {
    writer.root = object;
    PushCurrentObject(writer, object);
    return;
  }

  cJSON *current_object = GetCurrentObject(writer);

  if (writer.has_key && !cJSON_IsObject(current_object)) {
    JsonWriterError(writer, "Cannot add key to non-object context");
  }

  if (!writer.has_key && cJSON_IsObject(current_object)) {
    JsonWriterError(writer, "Cannot add item to object without a key for "+CJsonObjectToStringForDiagnostics(object));
  }

  if (writer.has_key) {
    cJSON_AddItemToObject(current_object, writer.current_key.c_str(), object);
    PushCurrentObject(writer, object);
    writer.has_key = false;
    writer.current_key = {};
  } else if (cJSON_IsArray(current_object)) {
    cJSON_AddItemToArray(current_object, object);
    PushCurrentObject(writer, object);
  } else {
    JsonWriterError(writer, "Cannot add object to non-array or non-object context"
                            " (this shouldn't be possible; internal error)");
  }
}

JsonWriter::JsonWriter()
{

}

JsonWriter::~JsonWriter()
{
  if (root) {
    cJSON_Delete(root);
  }
}

auto JsonWriter::BeginArray() -> void
{
  AddObject(*this, cJSON_CreateArray());
}

auto JsonWriter::BeginObject() -> void
{
  AddObject(*this, cJSON_CreateObject());
}

auto JsonWriter::EndObject() -> void
{
  if (GetCurrentObject(*this) == nullptr) {
    JsonWriterError(*this, "Cannot end object, current context is null");
  }

  if (!cJSON_IsObject(GetCurrentObject(*this))) {
    JsonWriterError(*this, "Cannot end object, current context is not an object");
  }

  PopCurrentObject(*this);
}

auto JsonWriter::EndArray() -> void
{
  PopCurrentObject(*this);
}

auto JsonWriter::Key(std::string_view key) -> JsonWriter&
{
  current_key = key;
  has_key = true;
  return *this;
}

auto JsonWriter::String(std::string_view value) -> void
{
  std::string str{value};
  AddObject(*this, cJSON_CreateString(str.c_str()));
}

auto JsonWriter::Number(double value) -> void
{
  AddObject(*this, cJSON_CreateNumber(value));
}

auto JsonWriter::Bool(bool value) -> void
{
  AddObject(*this, cJSON_CreateBool(value));
}

auto JsonWriter::Null() -> void
{
  AddObject(*this, cJSON_CreateNull());
}

auto JsonWriter::Raw(std::string_view json) -> void
{
  cJSON *value = cJSON_ParseWithLength(json.data(), json.size());
  if (!value) value = cJSON_CreateNull();
  bool container = cJSON_IsObject(value) || cJSON_IsArray(value);
  bool is_root = root == nullptr;
  AddObject(*this, value);
  // Nothing more goes into it.
  if (container && !is_root) PopCurrentObject(*this);
}

auto JsonWriter::AnotherWriter(JsonWriter &&other) -> void
{
  cJSON *value = other.TakeCJson();
  if (!value) value = cJSON_CreateNull();
  bool container = cJSON_IsObject(value) || cJSON_IsArray(value);
  bool is_root = root == nullptr;
  AddObject(*this, value);
  // Nothing more goes into it.
  if (container && !is_root) PopCurrentObject(*this);
}
