#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include <string_view>
#include <vector>

#include "text_buffer.h"

namespace zmora {
// Readable failure messages for positions; found by the check macros through ADL.
inline std::string to_test_string(const TextPos& p) {
  return "TextPos(" + std::to_string(p.line) + ", " + std::to_string(p.col) + ")";
}
}  // namespace zmora

namespace test {

struct Case {
  const char* name;
  void (*fn)();
};

inline std::vector<Case>& registry() {
  static std::vector<Case> r;
  return r;
}
inline int& check_count() {
  static int n = 0;
  return n;
}
inline int& failure_count() {
  static int n = 0;
  return n;
}
inline const char*& current_case() {
  static const char* name = "";
  return name;
}
// Directory holding shared test fixtures (CommonMark spec, etc.); set by main().
inline std::string& data_dir() {
  static std::string dir;
  return dir;
}

struct Registrar {
  Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline void fail(const char* file, int line, const std::string& what) {
  ++failure_count();
  std::fprintf(stderr, "  FAIL %s:%d [%s] %s\n", file, line, current_case(), what.c_str());
}

inline std::string quote(std::string_view s) {
  std::string out = "\"";
  for (unsigned char c : s) {
    if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\t') {
      out += "\\t";
    } else if (c < 0x20 || c == 0x7F || c == '"' || c == '\\') {
      char buf[8];
      std::snprintf(buf, sizeof buf, "\\x%02X", c);
      out += buf;
    } else {
      out += static_cast<char>(c);
    }
  }
  out += '"';
  return out;
}

namespace detail {
// True when `zmora::to_test_string(const T&)` exists; types opt in to readable
// failure messages by defining it next to the type.
template <class T, class = void>
struct has_to_test_string : std::false_type {};
template <class T>
struct has_to_test_string<T, std::void_t<decltype(to_test_string(std::declval<const T&>()))>> : std::true_type {};
}  // namespace detail

template <class T>
inline std::string str(const T& value) {
  if constexpr (std::is_convertible_v<T, std::string_view> && !std::is_arithmetic_v<T>) {
    return quote(value);
  } else if constexpr (std::is_same_v<T, bool>) {
    return value ? "true" : "false";
  } else if constexpr (std::is_pointer_v<T>) {
    return value ? "ptr" : "null";
  } else if constexpr (detail::has_to_test_string<T>::value) {
    return to_test_string(value);
  } else if constexpr (std::is_convertible_v<T, size_t> || std::is_enum_v<T>) {
    return std::to_string(static_cast<unsigned long long>(value));
  } else {
    return "<value>";
  }
}

inline int run(int argc, char** argv) {
  if (argc > 1) data_dir() = argv[1];
  const char* filter = argc > 2 ? argv[2] : nullptr;
  int cases = 0;
  int failed_cases = 0;
  for (const Case& c : registry()) {
    if (filter && !std::strstr(c.name, filter)) continue;
    ++cases;
    const int before = failure_count();
    current_case() = c.name;
    c.fn();
    if (failure_count() != before) ++failed_cases;
  }
  std::printf("%d test cases, %d checks, %d failures\n", cases, check_count(), failure_count());
  return failed_cases == 0 && failure_count() == 0 ? 0 : 1;
}

}  // namespace test

#define TEST_CASE(name)                                            \
  static void name();                                              \
  static ::test::Registrar name##_registrar(#name, &name);         \
  static void name()

#define CHECK(cond)                                                  \
  do {                                                               \
    ++::test::check_count();                                         \
    if (!(cond)) ::test::fail(__FILE__, __LINE__, "CHECK(" #cond ")"); \
  } while (0)

#define ZMORA_CHECK_REL(name, actual, op, limit)                                          \
  do {                                                                                       \
    ++::test::check_count();                                                                 \
    if (!((actual) op(limit))) {                                                             \
      ::test::fail(__FILE__, __LINE__, std::string(name "  actual=") + ::test::str(actual)); \
    }                                                                                        \
  } while (0)

#define CHECK_LT(actual, limit) ZMORA_CHECK_REL("CHECK_LT(" #actual ", " #limit ")", actual, <, limit)
#define CHECK_LE(actual, limit) ZMORA_CHECK_REL("CHECK_LE(" #actual ", " #limit ")", actual, <=, limit)
#define CHECK_GT(actual, limit) ZMORA_CHECK_REL("CHECK_GT(" #actual ", " #limit ")", actual, >, limit)
#define CHECK_GE(actual, limit) ZMORA_CHECK_REL("CHECK_GE(" #actual ", " #limit ")", actual, >=, limit)

#define CHECK_EQ(actual, expected)                                                        \
  do {                                                                                    \
    ++::test::check_count();                                                              \
    if (!((actual) == (expected))) {                                                      \
      ::test::fail(__FILE__, __LINE__,                                                    \
                   std::string("CHECK_EQ(" #actual ", " #expected ")  actual=") +         \
                       ::test::str(actual) + "  expected=" + ::test::str(expected));       \
    }                                                                                     \
  } while (0)
