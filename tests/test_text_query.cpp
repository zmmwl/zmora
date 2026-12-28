#include <string>

#include "md_parser.h"
#include "text_query.h"
#include "test_util.h"

using namespace zmora;

namespace {

const SearchOptions kDefaults;

// "line:col-endcol" for every hit.
std::string hits_text(const TextBuffer& buffer, std::string_view query, const SearchOptions& options) {
  std::string out;
  for (const SearchHit& hit : find_all(buffer, query, options, 1000)) {
    if (!out.empty()) out += ' ';
    out += std::to_string(hit.begin.line) + ":" + std::to_string(hit.begin.col) + "-" + std::to_string(hit.end.col);
  }
  return out;
}

}  // namespace

TEST_CASE(words_are_counted_by_script) {
  CHECK_EQ(count_words(""), 0u);
  CHECK_EQ(count_words("one two, three"), 3u);
  CHECK_EQ(count_words("a-b _c_ 42"), 4u);
  CHECK_EQ(count_words("  \n\t"), 0u);
  // A script with no spaces between words: every character is a word.
  CHECK_EQ(count_words("\xE4\xB8\xAD\xE6\x96\x87 \xE6\xB5\x8B\xE8\xAF\x95"), 4u);
  CHECK_EQ(count_words("\xE4\xB8\xAD\xE6\x96\x87,english\xE6\xB7\xB7\xE5\x90\x88"), 5u);
}

TEST_CASE(document_words_leave_out_what_is_not_shown) {
  TextBuffer buffer;
  buffer.load("# Head\n\nHello **world** [link](/url)\n\n- \xE4\xB8\xAD\xE6\x96\x87 item\n\n> quoted\n\n```\ncode here\n```\n\n"
              "| a **b** | c |\n| - | - |\n| x | y |\n");
  const Document doc = parse_markdown(buffer);
  CHECK_EQ(count_words(doc), 15u);
  // A paragraph of link definitions is shown as written, so its words count.
  TextBuffer definitions;
  definitions.load("[ref]: /target\n");
  CHECK_EQ(count_words(parse_markdown(definitions)), 2u);
}

TEST_CASE(text_is_found_forwards_and_backwards) {
  TextBuffer buffer;
  buffer.load("abc abc\nXyz xyz\n");
  CHECK_EQ(hits_text(buffer, "abc", kDefaults), "0:0-3 0:4-7");
  CHECK_EQ(hits_text(buffer, "xyz", kDefaults), "1:0-3 1:4-7");
  SearchOptions case_sensitive;
  case_sensitive.match_case = true;
  CHECK_EQ(hits_text(buffer, "xyz", case_sensitive), "1:4-7");
  CHECK_EQ(hits_text(buffer, "ABC", case_sensitive), "");

  SearchHit hit;
  CHECK(find_text(buffer, "abc", kDefaults, TextPos(0, 1), &hit));
  CHECK_EQ(hit.begin, TextPos(0, 4));
  CHECK_EQ(hit.end, TextPos(0, 7));
  CHECK(!find_text(buffer, "abc", kDefaults, TextPos(0, 5), &hit));
  CHECK(find_text(buffer, "xyz", kDefaults, TextPos(0, 5), &hit));
  CHECK_EQ(hit.begin, TextPos(1, 0));
  CHECK(!find_text(buffer, "zzz", kDefaults, TextPos(), &hit));
  CHECK(!find_text(buffer, "", kDefaults, TextPos(), &hit));

  CHECK(find_text_back(buffer, "abc", kDefaults, TextPos(1, 0), &hit));
  CHECK_EQ(hit.begin, TextPos(0, 4));
  CHECK(find_text_back(buffer, "abc", kDefaults, TextPos(0, 4), &hit));
  CHECK_EQ(hit.begin, TextPos(0, 0));
  CHECK(!find_text_back(buffer, "abc", kDefaults, TextPos(0, 0), &hit));
  // From past the end of the text: its last match.
  CHECK(find_text_back(buffer, "xyz", kDefaults, TextPos(9, 9), &hit));
  CHECK_EQ(hit.begin, TextPos(1, 4));
  CHECK(!find_text_back(buffer, "", kDefaults, TextPos(), &hit));
}

TEST_CASE(text_is_found_by_whole_word_only_when_asked) {
  TextBuffer buffer;
  buffer.load("cat catalog cat.\n");
  CHECK_EQ(hits_text(buffer, "cat", kDefaults), "0:0-3 0:4-7 0:12-15");
  SearchOptions whole;
  whole.whole_word = true;
  CHECK_EQ(hits_text(buffer, "cat", whole), "0:0-3 0:12-15");
  // A character of a script without spaces does not make a word longer.
  TextBuffer mixed;
  mixed.load("x\xE4\xB8\xAD" "x\nxx x\n");
  CHECK_EQ(hits_text(mixed, "x", kDefaults), "0:0-1 0:4-5 1:0-1 1:1-2 1:3-4");
  CHECK_EQ(hits_text(mixed, "x", whole), "0:0-1 0:4-5 1:3-4");
}

TEST_CASE(text_is_found_without_splitting_characters) {
  TextBuffer buffer;
  buffer.load("\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95\n");
  CHECK_EQ(hits_text(buffer, "\xE6\x96\x87\xE6\xB5\x8B", kDefaults), "0:3-9");
  // Bytes from the middle of a character are not a match, whichever side they are on.
  CHECK_EQ(hits_text(buffer, "\xB8\xAD\xE6", kDefaults), "");
  CHECK_EQ(hits_text(buffer, "\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95x", kDefaults), "");
  CHECK_EQ(find_all(buffer, "\xE6\xB5\x8B\xE8\xAF\x95", kDefaults, 10).size(), 1u);
  CHECK_EQ(find_all(buffer, "\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95", kDefaults, 0).size(), 0u);
}
