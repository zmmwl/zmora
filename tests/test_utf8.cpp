#include "test_util.h"
#include "utf8.h"

using namespace zmora;

TEST_CASE(utf8_decode_valid_sequences) {
  size_t len = 0;
  CHECK_EQ(utf8_decode("a", len), 0x61u);
  CHECK_EQ(len, 1u);
  CHECK_EQ(utf8_decode("\xC3\xA9", len), 0xE9u);  // é
  CHECK_EQ(len, 2u);
  CHECK_EQ(utf8_decode("\xE4\xB8\xAD", len), 0x4E2Du);  // 中
  CHECK_EQ(len, 3u);
  CHECK_EQ(utf8_decode("\xF0\x9F\x98\x80", len), 0x1F600u);  // 😀
  CHECK_EQ(len, 4u);
  CHECK_EQ(utf8_decode("\xEF\xBF\xBD", len), 0xFFFDu);
  CHECK_EQ(len, 3u);
}

TEST_CASE(utf8_decode_rejects_malformed_sequences) {
  size_t len = 99;
  // Truncated 3-byte sequence.
  CHECK_EQ(utf8_decode("\xE4\xB8", len), 0xFFFDu);
  CHECK_EQ(len, 1u);
  // Lead byte followed by a non-continuation byte.
  CHECK_EQ(utf8_decode("\xC3x", len), 0xFFFDu);
  CHECK_EQ(len, 1u);
  // Overlong encoding of '/'.
  CHECK_EQ(utf8_decode("\xC0\xAF", len), 0xFFFDu);
  // Surrogate encoded in UTF-8.
  CHECK_EQ(utf8_decode("\xED\xA0\x80", len), 0xFFFDu);
  // Beyond U+10FFFF.
  CHECK_EQ(utf8_decode("\xF5\x80\x80\x80", len), 0xFFFDu);
  // Stray continuation byte.
  CHECK_EQ(utf8_decode("\x80", len), 0xFFFDu);
  CHECK_EQ(len, 1u);
  len = 7;
  CHECK_EQ(utf8_decode("", len), 0u);
  CHECK_EQ(len, 0u);
}

TEST_CASE(utf8_encode_round_trips_through_decode) {
  const uint32_t cps[] = {0, 1, 0x7F, 0x80, 0x7FF, 0x800, 0xD7FF, 0xE000, 0xFFFF, 0x10000, 0x1F600, 0x10FFFF};
  for (uint32_t cp : cps) {
    std::string s;
    utf8_encode(cp, s);
    size_t len = 0;
    CHECK_EQ(utf8_decode(s, len), cp);
    CHECK_EQ(len, s.size());
    CHECK_EQ(s.size(), utf8_seq_len(static_cast<unsigned char>(s[0])));
  }
}

TEST_CASE(utf8_navigation_stays_on_character_boundaries) {
  const std::string s = "a\xE4\xB8\xAD\xF0\x9F\x98\x80z";  // a 中 😀 z
  CHECK_EQ(s.size(), 9u);
  CHECK_EQ(utf8_char_count(s), 4u);
  CHECK_EQ(utf16_length(s), 5u);
  CHECK_EQ(utf8_next(s, 0), 1u);
  CHECK_EQ(utf8_next(s, 1), 4u);
  CHECK_EQ(utf8_next(s, 4), 8u);
  CHECK_EQ(utf8_next(s, 8), 9u);
  CHECK_EQ(utf8_next(s, 9), 9u);
  CHECK_EQ(utf8_prev(s, 9), 8u);
  CHECK_EQ(utf8_prev(s, 8), 4u);
  CHECK_EQ(utf8_prev(s, 4), 1u);
  CHECK_EQ(utf8_prev(s, 1), 0u);
  CHECK_EQ(utf8_prev(s, 0), 0u);
  CHECK_EQ(utf8_align(s, 2), 1u);
  CHECK_EQ(utf8_align(s, 3), 1u);
  CHECK_EQ(utf8_align(s, 7), 4u);
  CHECK_EQ(utf8_align(s, 50), 9u);
}

TEST_CASE(utf8_validity_check) {
  CHECK(utf8_is_valid("plain ascii"));
  CHECK(utf8_is_valid("\xE4\xB8\xAD\xE6\x96\x87"));
  CHECK(utf8_is_valid("\xEF\xBF\xBD"));
  CHECK(!utf8_is_valid("\xE4\xB8"));
  CHECK(!utf8_is_valid("\xC0\xAF"));
  CHECK(!utf8_is_valid("\xED\xA0\x80"));
  CHECK(!utf8_is_valid("\xFF"));
}

TEST_CASE(utf16_conversion_round_trips) {
  const std::string s = "Hi \xE4\xB8\xAD\xF0\x9F\x98\x80 !";
  const std::u16string w = utf8_to_utf16(s);
  CHECK_EQ(w.size(), 8u);
  CHECK_EQ(w[3], 0x4E2Du);
  CHECK_EQ(w[4], 0xD83Du);
  CHECK_EQ(w[5], 0xDE00u);
  CHECK_EQ(utf16_to_utf8(w), s);
  // Lone surrogates are replaced rather than emitted as invalid UTF-8.
  const std::u16string lone = u"a\xD800" u"b";
  CHECK_EQ(utf16_to_utf8(lone), std::string("a\xEF\xBF\xBD" "b"));
}

TEST_CASE(ascii_helpers) {
  CHECK(iequals_ascii("Hello", "hELLO"));
  CHECK(!iequals_ascii("Hello", "Hell"));
  CHECK(is_ascii_space('\t'));
  CHECK(!is_ascii_space('x'));
  CHECK(is_ascii_alnum('7'));
  CHECK(!is_ascii_alnum('-'));
  CHECK_EQ(ascii_lower('Q'), 'q');
  CHECK_EQ(ascii_lower('q'), 'q');
}
