#ifndef FUCKSHELL51_JSON_H_
#define FUCKSHELL51_JSON_H_

#include <map>
#include <string>
#include <vector>

namespace fs51 {

// Minimal JSON DOM used to read GitHub release metadata.
struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };

  Type type = Type::Null;
  bool boolean = false;
  double number = 0;
  std::string string;
  std::vector<JsonValue> array;
  std::map<std::string, JsonValue> object;

  bool isNull() const { return type == Type::Null; }
  bool isObject() const { return type == Type::Object; }
  bool isArray() const { return type == Type::Array; }
  bool isString() const { return type == Type::String; }
  bool isBool() const { return type == Type::Bool; }

  const JsonValue* get(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
  }
  std::string stringOr(const std::string& key, const std::string& fallback = "") const {
    const JsonValue* value = get(key);
    if (value == nullptr || !value->isString()) return fallback;
    return value->string;
  }
  bool boolOr(const std::string& key, bool fallback = false) const {
    const JsonValue* value = get(key);
    if (value == nullptr || !value->isBool()) return fallback;
    return value->boolean;
  }
};

bool parseJson(const std::string& text, JsonValue& out, std::string* error = nullptr);

}  // namespace fs51

#endif  // FUCKSHELL51_JSON_H_