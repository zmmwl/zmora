#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zmora {

// A JSON (RFC 8259) value. Objects keep their members in document order.
class JsonValue {
 public:
  enum class Type : unsigned char { Null, Bool, Number, String, Array, Object };
  using Members = std::vector<std::pair<std::string, JsonValue>>;

  JsonValue() = default;
  JsonValue(std::nullptr_t) {}
  JsonValue(bool value);
  JsonValue(int value);
  JsonValue(int64_t value);
  JsonValue(double value);
  JsonValue(const char* value);
  JsonValue(std::string value);
  JsonValue(std::string_view value);
  JsonValue(std::vector<JsonValue> items);
  JsonValue(Members members);

  static JsonValue array();

  // Returns nullopt on malformed input and describes the problem in `error`, which is
  // cleared on success.
  // Nesting deeper than a fixed limit is rejected rather than risking the stack.
  static std::optional<JsonValue> parse(std::string_view text, std::string* error);
  static std::optional<JsonValue> parse(std::string_view text) { return parse(text, nullptr); }

  // `indent` below zero produces a single compact line.
  std::string dump(int indent = 2) const;

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_bool() const { return type_ == Type::Bool; }
  bool is_number() const { return type_ == Type::Number; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }

  // Each getter falls back when the value has another type.
  bool as_bool(bool fallback = false) const;
  int64_t as_int(int64_t fallback = 0) const;
  double as_double(double fallback = 0.0) const;
  const std::string& as_string() const;

  const JsonValue* find(std::string_view key) const;
  // Member of an object, or null when missing or not an object.
  const JsonValue& operator[](std::string_view key) const;
  // Element of an array; null when out of range or not an array.
  const JsonValue& at(size_t index) const;
  size_t size() const;

  // Building values. operator[] converts a non-object into an object.
  JsonValue& operator[](std::string_view key);
  void push_back(JsonValue value);
  void remove(std::string_view key);

 private:
  void dump_to(std::string& out, int indent, int level) const;

  Type type_ = Type::Null;
  bool bool_ = false;
  int64_t int_ = 0;
  double double_ = 0.0;
  bool integral_ = false;
  std::string string_;
  std::vector<JsonValue> array_;
  Members object_;
};

}  // namespace zmora
