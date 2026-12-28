#include "test_util.h"
#include "json.h"

#include <cmath>
#include <limits>

using namespace zmora;

namespace zmora {
inline std::string to_test_string(JsonValue::Type type) {
  const char* names[] = {"Null", "Bool", "Number", "String", "Array", "Object"};
  return names[static_cast<int>(type)];
}
}  // namespace zmora

namespace {

JsonValue parse_ok(std::string_view text) {
  std::string error = "untouched";
  std::optional<JsonValue> value = JsonValue::parse(text, &error);
  CHECK(value.has_value());
  CHECK_EQ(error, std::string());
  return value.has_value() ? std::move(*value) : JsonValue();
}

// Returns the error reported for malformed input, or "" when it unexpectedly parses.
std::string parse_error(std::string_view text) {
  std::string error = "untouched";
  std::optional<JsonValue> value = JsonValue::parse(text, &error);
  CHECK(!value.has_value());
  return value ? std::string() : error;
}

}  // namespace

TEST_CASE(json_parses_every_value_type) {
  const JsonValue v = parse_ok(
      R"({"name":"zmora","count":3,"ratio":2.5,"ok":true,"none":null,"list":[1,"two",false]})");
  CHECK(v.is_object());
  CHECK_EQ(v.size(), 6u);
  CHECK_EQ(v["name"].type(), JsonValue::Type::String);
  CHECK_EQ(v["name"].as_string(), std::string("zmora"));
  CHECK_EQ(v["count"].type(), JsonValue::Type::Number);
  CHECK_EQ(v["count"].as_int(), int64_t(3));
  CHECK_EQ(v["ratio"].type(), JsonValue::Type::Number);
  CHECK(std::fabs(v["ratio"].as_double() - 2.5) < 1e-12);
  CHECK_EQ(v["ok"].type(), JsonValue::Type::Bool);
  CHECK(v["ok"].as_bool());
  CHECK(v["none"].is_null());
  CHECK(v["list"].is_array());
  CHECK_EQ(v["list"].size(), 3u);
  CHECK_EQ(v["list"].at(0).as_int(), int64_t(1));
  CHECK_EQ(v["list"].at(1).as_string(), std::string("two"));
  CHECK(!v["list"].at(2).as_bool());
  CHECK(v["list"].at(3).is_null());
  CHECK(!v["list"].at(3).is_array());
}

TEST_CASE(json_accepts_whitespace_and_empty_containers) {
  CHECK(parse_ok(" \t\r\n 42 ").as_int() == 42);
  const JsonValue empty_array = parse_ok("  [ \n ] ");
  CHECK(empty_array.is_array());
  CHECK_EQ(empty_array.size(), 0u);
  const JsonValue empty_object = parse_ok("{}");
  CHECK(empty_object.is_object());
  CHECK_EQ(empty_object.size(), 0u);
  CHECK(parse_ok("[]").is_array());
  CHECK(parse_ok("[[] , {}]").is_array());
  CHECK(parse_ok("null").is_null());
  CHECK(parse_ok("true").as_bool());
  CHECK(!parse_ok("false").as_bool(true));
}

TEST_CASE(json_numbers) {
  CHECK(parse_ok("0").as_int() == 0);
  CHECK(parse_ok("-0").as_int() == 0);
  CHECK(parse_ok("-17").as_int() == -17);
  CHECK(parse_ok("1e2").as_double() == 100.0);
  CHECK(parse_ok("1E-2").as_double() == 0.01);
  CHECK(parse_ok("2.5e+1").as_double() == 25.0);
  CHECK(parse_ok("1.50").as_double() == 1.5);
  CHECK(std::fabs(parse_ok("0.1").as_double() - 0.1) < 1e-15);
  CHECK(parse_ok("9007199254740993").as_double() == 9007199254740992.0);
  CHECK(parse_ok("9007199254740993").as_int() == 9007199254740993LL);
  CHECK_EQ(parse_ok("-9223372036854775808").as_int(), std::numeric_limits<int64_t>::min());

  // Numbers that fit no integer format stay finite doubles.
  const JsonValue huge = parse_ok("1e400");
  CHECK(huge.is_number());
  CHECK_EQ(huge.as_double(), std::numeric_limits<double>::infinity());

  CHECK_EQ(parse_ok("[1,2]").at(0).as_double(), 1.0);
  CHECK_EQ(parse_ok("\"7\"").as_int(5), 5);
  CHECK_EQ(parse_ok("true").as_double(2.5), 2.5);
}

TEST_CASE(json_rejects_malformed_input) {
  CHECK(!parse_error("").empty());
  CHECK(!parse_error("{").empty());
  CHECK(!parse_error("[").empty());
  CHECK(!parse_error("[1,]").empty());
  CHECK(!parse_error("{\"a\":1,}").empty());
  CHECK(!parse_error("{\"a\" 1}").empty());
  CHECK(!parse_error("{a:1}").empty());
  CHECK(!parse_error("[1] 2").empty());
  CHECK(!parse_error("nul").empty());
  CHECK(!parse_error("True").empty());
  CHECK(!parse_error("\"unterminated").empty());
  CHECK(!parse_error("\"bad \\q escape\"").empty());
  CHECK(!parse_error("\"short \\u12\"").empty());
  CHECK(!parse_error("\"stray \\u").empty());
  CHECK(!parse_error("\"raw \n newline\"").empty());
  CHECK(!parse_error("01").empty());
  CHECK(!parse_error("1.").empty());
  CHECK(!parse_error(".5").empty());
  CHECK(!parse_error("1e").empty());
  CHECK(!parse_error("+1").empty());
  CHECK(!parse_error("-").empty());
}

TEST_CASE(json_reports_error_location) {
  std::string error;
  CHECK(!JsonValue::parse("{\n  \"a\": 1,\n  \"b\": ?\n}", &error).has_value());
  CHECK_EQ(error, std::string("value expected (line 3)"));
  CHECK(!JsonValue::parse("[1, 2, ", &error).has_value());
  CHECK_EQ(error, std::string("value expected (line 1)"));
  // Parsing without an error sink must not touch it, and still fails safely.
  CHECK(!JsonValue::parse("[1, 2, ").has_value());
}

TEST_CASE(json_rejects_pathological_nesting_without_overflowing_the_stack) {
  std::string bombs = std::string(500000, '[') + "]" ;
  std::string error;
  const std::optional<JsonValue> value = JsonValue::parse(bombs, &error);
  CHECK(!value.has_value());
  CHECK_EQ(error, std::string("value nested too deeply (line 1)"));

  // Nesting just inside the limit is fine.
  std::string deep(200, '[');
  deep += std::string(200, ']');
  CHECK(JsonValue::parse(deep).has_value());
}

TEST_CASE(json_strings_and_escapes) {
  CHECK_EQ(parse_ok(R"("a\"b\\c\/d")").as_string(), std::string("a\"b\\c/d"));
  CHECK_EQ(parse_ok(R"("\b\f\n\r\t")").as_string(), std::string("\b\f\n\r\t"));
  CHECK_EQ(parse_ok(R"("\u4e2d\u6587")").as_string(), std::string("\xE4\xB8\xAD\xE6\x96\x87"));
  // Surrogate pairs combine; unpaired surrogates become U+FFFD.
  CHECK_EQ(parse_ok(R"("\ud83d\ude00")").as_string(), std::string("\xF0\x9F\x98\x80"));
  CHECK_EQ(parse_ok(R"("\ud83dA")").as_string(), std::string("\xEF\xBF\xBD" "A"));
  CHECK_EQ(parse_ok(R"("\udc00")").as_string(), std::string("\xEF\xBF\xBD"));
  CHECK_EQ(parse_ok(R"("\uD83D\uDE00")").as_string(), std::string("\xF0\x9F\x98\x80"));
  CHECK_EQ(parse_ok("\"caf\xC3\xA9 \xE4\xB8\xAD\"").as_string(), std::string("caf\xC3\xA9 \xE4\xB8\xAD"));
  // A bare backslash-u sequence must be written as "\\u" to survive.
  CHECK_EQ(parse_ok(R"("\\u0041")").as_string(), std::string("\\u0041"));
}

TEST_CASE(json_object_lookup_and_typed_fallbacks) {
  const JsonValue v = parse_ok(R"({"s":"x","n":7,"b":false,"child":{"k":[1]}})");
  CHECK(v.find("missing") == nullptr);
  CHECK(v.find("s") != nullptr);
  CHECK(v["child"].find("k")->at(0).as_int() == 1);
  CHECK(v["child"].find("k")->find("k") == nullptr);

  // A non-object has no members, and an out-of-range index reads as null.
  const JsonValue scalar = parse_ok("5");
  CHECK(scalar.find("k") == nullptr);
  CHECK(scalar.at(0).is_null());

  CHECK_EQ(v["s"].as_string(), std::string("x"));
  CHECK_EQ(v["missing"].as_string(), std::string());
  CHECK_EQ(v["n"].as_string(), std::string());
  CHECK_EQ(v["b"].as_string(), std::string());
  CHECK(v["s"].as_bool(true));
  CHECK(!v["b"].as_bool(true));
}

TEST_CASE(json_dump_round_trips) {
  const std::string text =
      R"({"a":[1,2.5,-3,true,false,null,"x"],"o":{"k":"v"},"s":"line\nquote\" slash\\ \u4e2d"})";
  const JsonValue value = parse_ok(text);
  for (const int indent : {-1, 0, 2, 4}) {
    const std::string dumped = value.dump(indent);
    const JsonValue again = parse_ok(dumped);
    CHECK_EQ(again.dump(-1), value.dump(-1));
  }
  CHECK_EQ(value.dump(-1), std::string(
      R"({"a":[1,2.5,-3,true,false,null,"x"],"o":{"k":"v"},"s":"line\nquote\" slash\\ 中"})"));
  CHECK_EQ(parse_ok("[]").dump(2), std::string("[]"));
  CHECK_EQ(parse_ok("{}").dump(2), std::string("{}"));
  CHECK_EQ(parse_ok("[1,{\"a\":2}]").dump(2), std::string("[\n  1,\n  {\n    \"a\": 2\n  }\n]"));

  // Doubles print in the shortest form that reads back identically.
  CHECK_EQ(parse_ok("0.1").dump(-1), std::string("0.1"));
  CHECK_EQ(parse_ok("1.50").dump(-1), std::string("1.5"));
  CHECK_EQ(parse_ok("1e21").dump(-1), std::string("1e+21"));
  CHECK_EQ(parse_ok("2.2250738585072014e-308").dump(-1), std::string("2.2250738585072014e-308"));

  // Control characters are escaped on output.
  JsonValue noisy(std::string("a\x01\x1f\x7f"));
  CHECK_EQ(noisy.dump(-1), std::string("\"a\\u0001\\u001f\x7f\""));
}

TEST_CASE(json_building_values) {
  JsonValue settings;
  settings["window"]["width"] = 1200;
  settings["window"]["height"] = int64_t(800);
  settings["name"] = "zmora";
  settings["recent"] = JsonValue::array();
  settings["recent"].push_back("a.md");
  settings["recent"].push_back(std::string("b.md"));
  settings["zoom"] = 1.25;
  settings.remove("name");

  CHECK(settings.is_object());
  CHECK_EQ(settings.dump(-1), std::string(R"({"window":{"width":1200,"height":800},"recent":["a.md","b.md"],"zoom":1.25})"));

  // Indexing replaces a non-object value.
  JsonValue replaced = 5;
  replaced["k"] = true;
  CHECK_EQ(replaced.dump(-1), std::string(R"({"k":true})"));

  JsonValue list = "text";
  list.push_back(1);
  CHECK(list.is_array());
  CHECK_EQ(list.dump(-1), std::string("[1]"));
}
