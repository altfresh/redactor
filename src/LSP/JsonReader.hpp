#pragma once

#include "Basics/TempStringBuf.hpp"
#include "Basics/Types.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"
#include <functional>
#include <string>
#include <vector>

struct JsonReader 
{
  using Errors = std::vector<std::string>;

  cJSON *root;
  Errors &errors;
  TempStringBuf temp_;

  JsonReader(cJSON *root, Errors &errors) : root(root), errors(errors), temp_("") {}

  inline auto DumpErrors() -> bool
  {
    for (auto &err : errors) {
      Doctor::LogError("JSON Reading error: %s", err.c_str());
    }
    return errors.size() > 0;
  }

  inline auto Key(std::string_view key) -> JsonReader
  {
    /* dummy out */
    if (root == nullptr) {
      return JsonReader(nullptr, errors);
    }

    if (!cJSON_IsObject(root)) {
      errors.push_back("Expected object");
    }
    
    temp_ = key;
    cJSON *obj = cJSON_GetObjectItemCaseSensitive(root, temp_.c_str());

    if (obj == nullptr) {
      errors.push_back(std::string("Can't find key: ")+temp_.c_str());
    }

    return JsonReader(obj, errors);
  }

  inline auto HasKey(std::string_view key) -> bool 
  {
    if (root == nullptr) {
      return false;
    }
    if (!cJSON_IsObject(root)) {
      return false;
    }

    temp_ = key;

    cJSON *obj = cJSON_GetObjectItemCaseSensitive(root, temp_.c_str());
    return obj != nullptr;
  }

  inline auto GetObject(std::function<void(JsonReader)> callback) -> void
  {
    if (root) {
      if (!cJSON_IsObject(root)) {
        errors.push_back("Expected object");
      } else {
        callback(*this);
      }
    }
  }

  inline auto GetArray(std::function<bool(JsonReader)> callback) -> void
  {
    if (root) {
      if (!cJSON_IsArray(root)) {
        errors.push_back("Expected array");
      } else {
        for (cJSON *child = root->child; child != nullptr; child = child->next) {
          if (callback(JsonReader(child, errors))) {
            break;
          }
        }
      }
    }
  }

  inline auto GetString(std::string &dest) -> void
  {
    if (root) {
      if (!cJSON_IsString(root)) {
        errors.push_back("Expected string value");
      } else {
        dest = cJSON_GetStringValue(root);
      }
    }
  }

  inline auto GetUZ(UZ &dest) -> void 
  {
    if (root) {
      if (!cJSON_IsNumber(root)) {
        errors.push_back("Expected number value");
      } else {
        dest = root->valuedouble;
      }
    }
  }

  inline auto GetNumber(double &dest) -> void
  {
    if (root) {
      if (!cJSON_IsNumber(root)) {
        errors.push_back("Expected number value");
      } else {
        dest = root->valuedouble;
      }
    }
  }

  inline auto GetBool(bool &dest) -> void
  {
    if (root) {
      if (!cJSON_IsBool(root)) {
        errors.push_back("Expected boolean value");
      } else {
        dest = root->valueint;
      }
    }
  }
};