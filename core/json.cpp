#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "utf8.h"

namespace zmora {

namespace {

constexpr int kMaxDepth = 200;

const JsonValue kNull;
const std::string kEmptyString;

void set_error(std::string* error, std::string_view text, size_t position, const char* message) {
  if (!error) return;
  size_t line = 1;
  for (size_t i = 0; i < position && i < text.size(); ++i) line += text[i] == '\n';
  *error = std::string(message) + " (line " + std::to_string(line) + ")";
}

class Parser {
 public:
  Parser(std::string_view text, std::string* error) : text_(text), error_(error) {}

  bool parse(JsonValue& out) {
    skip_space();
    if (!parse_value(out, 0)) return false;
    skip_space();
    if (pos_ != text_.size()) return fail("unexpected text after the JSON value");
    return true;
  }

 private:
  bool fail(const char* message) {
    set_error(error_, text_, pos_, message);
    return false;
  }

  void skip_space() {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
      ++pos_;
    }
  }

  bool literal(std::string_view word) {
    if (text_.substr(pos_, word.size()) != word) return false;
    pos_ += word.size();
    return true;
  }

  bool parse_value(JsonValue& out, int depth) {
    if (depth > kMaxDepth) return fail("value nested too deeply");
    if (pos_ >= text_.size()) return fail("value expected");
    switch (text_[pos_]) {
      case '{':
        return parse_object(out, depth);
      case '[':
        return parse_array(out, depth);
      case '"': {
        std::string s;
        if (!parse_string(s)) return false;
        out = JsonValue(std::move(s));
        return true;
      }
      case 't':
        if (!literal("true")) return fail("invalid literal");
        out = JsonValue(true);
        return true;
      case 'f':
        if (!literal("false")) return fail("invalid literal");
        out = JsonValue(false);
        return true;
      case 'n':
        if (!literal("null")) return fail("invalid literal");
        out = JsonValue();
        return true;
      default:
        if (text_[pos_] == '-' || (text_[pos_] >= '0' && text_[pos_] <= '9')) return parse_number(out);
        return fail("value expected");
    }
  }

  bool parse_object(JsonValue& out, int depth) {
    ++pos_;  // '{'
    JsonValue::Members members;
    skip_space();
    if (pos_ < text_.size() && text_[pos_] == '}') {
      ++pos_;
      out = JsonValue(std::move(members));
      return true;
    }
    for (;;) {
      skip_space();
      if (pos_ >= text_.size() || text_[pos_] != '"') return fail("object key expected");
      std::string key;
      if (!parse_string(key)) return false;
      skip_space();
      if (pos_ >= text_.size() || text_[pos_] != ':') return fail("':' expected after object key");
      ++pos_;
      skip_space();
      JsonValue value;
      if (!parse_value(value, depth + 1)) return false;
      members.emplace_back(std::move(key), std::move(value));
      skip_space();
      if (pos_ < text_.size() && text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (pos_ < text_.size() && text_[pos_] == '}') {
        ++pos_;
        break;
      }
      return fail("',' or '}' expected in object");
    }
    out = JsonValue(std::move(members));
    return true;
  }

  bool parse_array(JsonValue& out, int depth) {
    ++pos_;  // '['
    std::vector<JsonValue> items;
    skip_space();
    if (pos_ < text_.size() && text_[pos_] == ']') {
      ++pos_;
      out = JsonValue(std::move(items));
      return true;
    }
    for (;;) {
      skip_space();
      JsonValue value;
      if (!parse_value(value, depth + 1)) return false;
      items.push_back(std::move(value));
      skip_space();
      if (pos_ < text_.size() && text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (pos_ < text_.size() && text_[pos_] == ']') {
        ++pos_;
        break;
      }
      return fail("',' or ']' expected in array");
    }
    out = JsonValue(std::move(items));
    return true;
  }

  bool parse_number(JsonValue& out) {
    const size_t start = pos_;
    if (text_[pos_] == '-') ++pos_;
    if (pos_ >= text_.size()) return fail("number expected");
    if (text_[pos_] == '0') {
      ++pos_;
    } else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    } else {
      return fail("number expected");
    }
    bool integral = true;
    if (pos_ < text_.size() && text_[pos_] == '.') {
      integral = false;
      ++pos_;
      if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') return fail("digit expected after '.'");
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      integral = false;
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') return fail("exponent digit expected");
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    const std::string token(text_.substr(start, pos_ - start));
    if (integral) {
      errno = 0;
      char* end = nullptr;
      const long long value = std::strtoll(token.c_str(), &end, 10);
      if (errno == 0 && end == token.c_str() + token.size()) {
        out = JsonValue(static_cast<int64_t>(value));
        return true;
      }
    }
    out = JsonValue(std::strtod(token.c_str(), nullptr));
    return true;
  }

  unsigned hex4(size_t at, bool& ok) const {
    ok = at + 4 <= text_.size();
    if (!ok) return 0;
    unsigned value = 0;
    for (size_t i = at; i < at + 4; ++i) {
      const char c = text_[i];
      value <<= 4;
      if (c >= '0' && c <= '9') {
        value |= static_cast<unsigned>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        value |= static_cast<unsigned>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        value |= static_cast<unsigned>(c - 'A' + 10);
      } else {
        ok = false;
        return 0;
      }
    }
    return value;
  }

  // Decodes the escape sequence at `pos_` (just past the backslash) into `out`.
  bool parse_escape(std::string& out) {
    if (pos_ >= text_.size()) return fail("unterminated escape sequence");
    const char c = text_[pos_++];
    switch (c) {
      case '"':
      case '\\':
      case '/':
        out.push_back(c);
        return true;
      case 'b':
        out.push_back('\b');
        return true;
      case 'f':
        out.push_back('\f');
        return true;
      case 'n':
        out.push_back('\n');
        return true;
      case 'r':
        out.push_back('\r');
        return true;
      case 't':
        out.push_back('\t');
        return true;
      case 'u':
        break;
      default:
        return fail("invalid escape sequence");
    }
    bool ok = false;
    uint32_t cp = hex4(pos_, ok);
    if (!ok) return fail("invalid \\u escape");
    pos_ += 4;
    if (cp >= 0xD800 && cp <= 0xDBFF) {
      // High surrogate: a low surrogate must follow as its own \u escape.
      if (text_.substr(pos_, 2) == "\\u") {
        bool low_ok = false;
        const unsigned low = hex4(pos_ + 2, low_ok);
        if (low_ok && low >= 0xDC00 && low <= 0xDFFF) {
          cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
          pos_ += 6;
        } else {
          cp = 0xFFFD;
        }
      } else {
        cp = 0xFFFD;
      }
    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
      cp = 0xFFFD;
    }
    utf8_encode(cp, out);
    return true;
  }

  bool parse_string(std::string& out) {
    ++pos_;  // opening quote
    for (;;) {
      if (pos_ >= text_.size()) return fail("unterminated string");
      const unsigned char c = static_cast<unsigned char>(text_[pos_++]);
      if (c == '"') return true;
      if (c == '\\') {
        if (!parse_escape(out)) return false;
      } else if (c < 0x20) {
        return fail("control character in string");
      } else {
        out.push_back(static_cast<char>(c));
      }
    }
  }

  std::string_view text_;
  size_t pos_ = 0;
  std::string* error_;
};

void dump_string(const std::string& s, std::string& out) {
  static const char* kHex = "0123456789abcdef";
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out.push_back(kHex[c >> 4]);
          out.push_back(kHex[c & 15]);
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  out.push_back('"');
}

// Shortest decimal form of `value` that reads back as the same double.
std::string format_double(double value) {
  char buf[40];
  for (int precision = 15; precision <= 17; ++precision) {
    std::snprintf(buf, sizeof buf, "%.*g", precision, value);
    if (std::strtod(buf, nullptr) == value) break;
  }
  return buf;
}

}  // namespace

JsonValue::JsonValue(std::vector<JsonValue> items) : type_(Type::Array), array_(std::move(items)) {}

void JsonValue::dump_to(std::string& out, int indent, int level) const {
  const auto newline = [&](int depth) {
    if (indent < 0) return;
    out.push_back('\n');
    out.append(static_cast<size_t>(indent * depth), ' ');
  };
  switch (type_) {
    case Type::Null:
      out += "null";
      break;
    case Type::Bool:
      out += bool_ ? "true" : "false";
      break;
    case Type::Number:
      if (integral_) {
        out += std::to_string(int_);
      } else {
        out += format_double(double_);
      }
      break;
    case Type::String:
      dump_string(string_, out);
      break;
    case Type::Array:
      out.push_back('[');
      for (size_t i = 0; i < array_.size(); ++i) {
        if (i > 0) out.push_back(',');
        newline(level + 1);
        array_[i].dump_to(out, indent, level + 1);
      }
      if (!array_.empty()) newline(level);
      out.push_back(']');
      break;
    case Type::Object:
      out.push_back('{');
      for (size_t i = 0; i < object_.size(); ++i) {
        if (i > 0) out.push_back(',');
        newline(level + 1);
        dump_string(object_[i].first, out);
        out.push_back(':');
        if (indent >= 0) out.push_back(' ');
        object_[i].second.dump_to(out, indent, level + 1);
      }
      if (!object_.empty()) newline(level);
      out.push_back('}');
      break;
  }
}

JsonValue::JsonValue(bool value) : type_(Type::Bool), bool_(value) {}
JsonValue::JsonValue(int value) : type_(Type::Number), int_(value), integral_(true) {}
JsonValue::JsonValue(int64_t value) : type_(Type::Number), int_(value), integral_(true) {}
JsonValue::JsonValue(double value) : type_(Type::Number), double_(value), integral_(false) {}
JsonValue::JsonValue(const char* value) : type_(Type::String), string_(value) {}
JsonValue::JsonValue(std::string value) : type_(Type::String), string_(std::move(value)) {}
JsonValue::JsonValue(std::string_view value) : type_(Type::String), string_(value) {}
JsonValue::JsonValue(Members members)
    : type_(Type::Object), object_(std::move(members)) {}

JsonValue JsonValue::array() {
  JsonValue v;
  v.type_ = Type::Array;
  return v;
}

std::optional<JsonValue> JsonValue::parse(std::string_view text, std::string* error) {
  JsonValue value;
  if (!Parser(text, error).parse(value)) return std::nullopt;
  if (error) error->clear();
  return value;
}

std::string JsonValue::dump(int indent) const {
  std::string out;
  dump_to(out, indent, 0);
  return out;
}

bool JsonValue::as_bool(bool fallback) const { return type_ == Type::Bool ? bool_ : fallback; }

int64_t JsonValue::as_int(int64_t fallback) const {
  if (type_ != Type::Number) return fallback;
  return integral_ ? int_ : static_cast<int64_t>(double_);
}

double JsonValue::as_double(double fallback) const {
  if (type_ != Type::Number) return fallback;
  return integral_ ? static_cast<double>(int_) : double_;
}

const std::string& JsonValue::as_string() const { return type_ == Type::String ? string_ : kEmptyString; }

const JsonValue* JsonValue::find(std::string_view key) const {
  if (type_ != Type::Object) return nullptr;
  for (const auto& member : object_) {
    if (member.first == key) return &member.second;
  }
  return nullptr;
}

const JsonValue& JsonValue::at(size_t index) const {
  if (type_ != Type::Array || index >= array_.size()) return kNull;
  return array_[index];
}

size_t JsonValue::size() const {
  switch (type_) {
    case JsonValue::Type::Array:
      return array_.size();
    case JsonValue::Type::Object:
      return object_.size();
    default:
      return 0;
  }
}

const JsonValue& JsonValue::operator[](std::string_view key) const {
  const JsonValue* found = find(key);
  return found ? *found : kNull;
}

JsonValue& JsonValue::operator[](std::string_view key) {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    object_.clear();
  }
  for (auto& member : object_) {
    if (member.first == key) return member.second;
  }
  object_.emplace_back(std::string(key), JsonValue());
  return object_.back().second;
}

void JsonValue::push_back(JsonValue value) {
  if (type_ != Type::Array) {
    type_ = Type::Array;
    array_.clear();
  }
  array_.push_back(std::move(value));
}

void JsonValue::remove(std::string_view key) {
  if (type_ != Type::Object) return;
  for (auto it = object_.begin(); it != object_.end(); ++it) {
    if (it->first == key) {
      object_.erase(it);
      return;
    }
  }
}

}  // namespace zmora
