#include "test_util.h"
#include "text_buffer.h"
#include "utf8.h"

#include <string>
#include <vector>

using namespace zmora;

namespace {

// Types `text` one character at a time at the end of the buffer, like a keyboard would.
void type(TextBuffer& b, std::string_view text) {
  for (size_t i = 0; i < text.size();) {
    const size_t len = utf8_seq_len(static_cast<unsigned char>(text[i]));
    const TextPos end(b.line_count() - 1, b.line(b.line_count() - 1).size());
    b.insert(end, text.substr(i, len));
    i += len;
  }
}

// Presses Backspace `times` times at the end of the buffer.
void backspace(TextBuffer& b, size_t times) {
  for (size_t i = 0; i < times; ++i) {
    const TextPos end(b.line_count() - 1, b.line(b.line_count() - 1).size());
    b.erase(b.prev_pos(end), end);
  }
}

}  // namespace

TEST_CASE(text_buffer_load_splits_lines_and_detects_line_endings) {
  TextBuffer b;
  b.load("a\r\nbb\r\nccc");
  CHECK_EQ(b.line_count(), 3u);
  CHECK_EQ(b.line(0), std::string_view("a"));
  CHECK_EQ(b.line(1), std::string_view("bb"));
  CHECK_EQ(b.line(2), std::string_view("ccc"));
  CHECK(b.eol_style() == EolStyle::CrLf);
  CHECK_EQ(b.text(), std::string("a\r\nbb\r\nccc"));

  b.load("a\nbb\n");
  CHECK(b.eol_style() == EolStyle::Lf);
  CHECK_EQ(b.line_count(), 3u);
  CHECK_EQ(b.line(2), std::string_view(""));
  CHECK_EQ(b.text(), std::string("a\nbb\n"));

  b.load("a\rbb\r");
  CHECK(b.eol_style() == EolStyle::Cr);
  CHECK_EQ(b.line_count(), 3u);
  CHECK_EQ(b.text(), std::string("a\rbb\r"));

  // Mixed endings keep the majority style.
  b.load("a\r\nb\nc\nd\n");
  CHECK(b.eol_style() == EolStyle::Lf);
  CHECK_EQ(b.line_count(), 5u);

  // No line break at all: the style is left alone.
  b.set_eol_style(EolStyle::CrLf);
  b.load("single line");
  CHECK(b.eol_style() == EolStyle::CrLf);
  CHECK_EQ(b.line_count(), 1u);
}

TEST_CASE(text_buffer_empty_state) {
  TextBuffer b;
  CHECK(b.empty());
  CHECK_EQ(b.line_count(), 1u);
  CHECK_EQ(b.line(0), std::string_view(""));
  CHECK_EQ(b.length(), 0u);
  CHECK_EQ(b.text(), std::string(""));
  CHECK(!b.is_modified());
  CHECK_EQ(b.clamp(TextPos{5, 7}), TextPos(0, 0));
}

TEST_CASE(text_buffer_offsets_round_trip) {
  TextBuffer b;
  b.load("one\ntwo\nthree");
  CHECK_EQ(b.length(), 13u);
  CHECK_EQ(b.offset_of(TextPos{0, 0}), 0u);
  CHECK_EQ(b.offset_of(TextPos{1, 1}), 5u);
  CHECK_EQ(b.offset_of(TextPos{2, 5}), 13u);
  // Out-of-range positions clamp to the end.
  CHECK_EQ(b.offset_of(TextPos{9, 0}), 13u);

  CHECK_EQ(b.pos_at(0), TextPos(0, 0));
  CHECK_EQ(b.pos_at(2), TextPos(0, 2));
  // An offset on the terminator is the end of that line.
  CHECK_EQ(b.pos_at(3), TextPos(0, 3));
  CHECK_EQ(b.pos_at(4), TextPos(1, 0));
  CHECK_EQ(b.pos_at(8), TextPos(2, 0));
  CHECK_EQ(b.pos_at(13), TextPos(2, 5));
  CHECK_EQ(b.pos_at(999999), TextPos(2, 5));

  for (size_t offset = 0; offset <= b.length(); ++offset) {
    const TextPos p = b.pos_at(offset);
    CHECK(b.offset_of(p) == offset || offset == 3 || offset == 7);
  }
}

TEST_CASE(text_buffer_navigation_respects_utf8_and_line_boundaries) {
  TextBuffer b;
  b.load("a\xE4\xB8\xAD" "b\nxy");
  CHECK_EQ(b.line(0), std::string_view("a\xE4\xB8\xAD" "b"));

  TextPos p(0, 0);
  p = b.next_pos(p);
  CHECK_EQ(p, TextPos(0, 1));
  p = b.next_pos(p);
  CHECK_EQ(p, TextPos(0, 4));
  p = b.next_pos(p);
  CHECK_EQ(p, TextPos(0, 5));
  // Moving right off the end of a line lands on the next line.
  p = b.next_pos(p);
  CHECK_EQ(p, TextPos(1, 0));
  p = b.next_pos(p);
  CHECK_EQ(p, TextPos(1, 1));
  p = b.next_pos(p);
  CHECK_EQ(p, TextPos(1, 2));
  // Already at the very end: stays put.
  CHECK_EQ(b.next_pos(p), p);

  p = b.prev_pos(p);
  CHECK_EQ(p, TextPos(1, 1));
  p = b.prev_pos(p);
  CHECK_EQ(p, TextPos(1, 0));
  // Moving left off the start of a line lands at the end of the previous line.
  p = b.prev_pos(p);
  CHECK_EQ(p, TextPos(0, 5));
  p = b.prev_pos(p);
  CHECK_EQ(p, TextPos(0, 4));
  p = b.prev_pos(p);
  CHECK_EQ(p, TextPos(0, 1));
  p = b.prev_pos(p);
  CHECK_EQ(p, TextPos(0, 0));
  CHECK_EQ(b.prev_pos(p), p);

  // Columns inside a multi-byte character snap back to its first byte.
  CHECK_EQ(b.clamp(TextPos{0, 2}), TextPos(0, 1));
  CHECK_EQ(b.clamp(TextPos{0, 3}), TextPos(0, 1));
  CHECK_EQ(b.clamp(TextPos{0, 42}), TextPos(0, 5));
}

TEST_CASE(text_buffer_replace_within_one_line) {
  TextBuffer b;
  b.load("the quick brown fox");

  b.insert(TextPos{0, 4}, "very ");
  CHECK_EQ(b.line(0), std::string_view("the very quick brown fox"));

  b.erase(TextPos{0, 4}, TextPos{0, 9});
  CHECK_EQ(b.line(0), std::string_view("the quick brown fox"));

  b.replace(TextPos{0, 10}, TextPos{0, 15}, "slow");
  CHECK_EQ(b.line(0), std::string_view("the quick slow fox"));

  // Out-of-order endpoints are accepted.
  b.replace(TextPos{0, 0}, TextPos{0, 3}, "a");
  CHECK_EQ(b.line(0), std::string_view("a quick slow fox"));
  CHECK_EQ(b.line_count(), 1u);

  // A no-op edit changes nothing and is not recorded.
  b.replace(TextPos{0, 2}, TextPos{0, 2}, "");
  CHECK_EQ(b.line(0), std::string_view("a quick slow fox"));
}

TEST_CASE(text_buffer_replace_across_lines) {
  TextBuffer b;
  b.load("alpha\nbeta\ngamma\ndelta");

  // Splitting a line.
  b.insert(TextPos{0, 2}, "\n");
  CHECK_EQ(b.text(), std::string("al\npha\nbeta\ngamma\ndelta"));
  CHECK_EQ(b.line_count(), 5u);

  // Multi-line insertion in the middle of a line.
  b.insert(TextPos{2, 1}, "1\n2\n3");
  CHECK_EQ(b.text(), std::string("al\npha\nb1\n2\n3eta\ngamma\ndelta"));
  CHECK_EQ(b.line_count(), 7u);

  // Deleting a range spanning several lines joins the outer lines.
  b.erase(TextPos{2, 1}, TextPos{4, 1});
  CHECK_EQ(b.text(), std::string("al\npha\nbeta\ngamma\ndelta"));
  CHECK_EQ(b.line_count(), 5u);

  // Replacing whole lines with other lines.
  b.replace(TextPos{1, 0}, TextPos{3, 5}, "B\nG");
  CHECK_EQ(b.text(), std::string("al\nB\nG\ndelta"));
  CHECK_EQ(b.offset_of(TextPos{2, 1}), 6u);

  // Deleting everything, including the last line break.
  b.erase(TextPos{0, 0}, TextPos{3, 5});
  CHECK(b.empty());
  CHECK_EQ(b.line_count(), 1u);

  // Pasted text carrying CR or CRLF is normalized.
  b.load("x");
  b.insert(TextPos{0, 1}, "a\r\nb\rc\nd");
  CHECK_EQ(b.text(), std::string("xa\nb\nc\nd"));
}

TEST_CASE(text_buffer_substring) {
  TextBuffer b;
  b.load("alpha\nbeta\ngamma");
  CHECK_EQ(b.substring(TextPos{0, 1}, TextPos{0, 4}), std::string("lph"));
  CHECK_EQ(b.substring(TextPos{0, 3}, TextPos{2, 2}), std::string("ha\nbeta\nga"));
  CHECK_EQ(b.substring(TextPos{2, 2}, TextPos{0, 3}), std::string("ha\nbeta\nga"));
  CHECK_EQ(b.substring(TextPos{1, 0}, TextPos{1, 0}), std::string(""));
}

TEST_CASE(text_buffer_typed_characters_merge_into_one_undo_step_per_word) {
  TextBuffer b;
  type(b, "hello");
  CHECK_EQ(b.text(), std::string("hello"));
  b.undo();
  CHECK(b.empty());
  CHECK(!b.can_undo());

  type(b, "hello world");
  CHECK_EQ(b.text(), std::string("hello world"));
  b.undo();
  CHECK_EQ(b.text(), std::string("hello "));
  b.undo();
  CHECK_EQ(b.text(), std::string("hello"));
  b.undo();
  CHECK(b.empty());

  CHECK(b.redo());
  CHECK_EQ(b.text(), std::string("hello"));
  CHECK(b.redo());
  CHECK_EQ(b.text(), std::string("hello "));
  CHECK(b.redo());
  CHECK_EQ(b.text(), std::string("hello world"));
  CHECK(!b.can_redo());
}

TEST_CASE(text_buffer_consecutive_deletions_merge_by_direction) {
  TextBuffer b;
  b.load("abcdef");
  backspace(b, 2);
  CHECK_EQ(b.text(), std::string("abcd"));
  b.undo();
  CHECK_EQ(b.text(), std::string("abcdef"));

  // Forward deletions from the same spot.
  for (int i = 0; i < 3; ++i) b.erase(TextPos{0, 1}, TextPos{0, 2});
  CHECK_EQ(b.text(), std::string("aef"));
  b.undo();
  CHECK_EQ(b.text(), std::string("abcdef"));

  // Deleting elsewhere starts a new step: "abcdef" -> "acdef" -> "acde".
  b.erase(TextPos{0, 1}, TextPos{0, 2});
  b.erase(TextPos{0, 4}, TextPos{0, 5});
  CHECK_EQ(b.text(), std::string("acde"));
  b.undo();
  CHECK_EQ(b.text(), std::string("acdef"));

  // Replacing (delete + insert at the same place) is one step.
  b.replace(TextPos{0, 2}, TextPos{0, 4}, "XY");
  CHECK_EQ(b.text(), std::string("acXYf"));
  b.undo();
  CHECK_EQ(b.text(), std::string("acdef"));
}

TEST_CASE(text_buffer_undo_steps_break_on_caret_jump) {
  TextBuffer b;
  type(b, "ab");
  b.close_undo_step();
  type(b, "cd");
  b.undo();
  CHECK_EQ(b.text(), std::string("ab"));
  b.undo();
  CHECK(b.empty());

  // Typing at a different position is not contiguous and never merges.
  type(b, "ab");
  b.insert(TextPos{0, 0}, "x");
  b.undo();
  CHECK_EQ(b.text(), std::string("ab"));
}

TEST_CASE(text_buffer_edit_groups_undo_and_redo_together) {
  TextBuffer b;
  b.load("l1\nl2\nl3\nl4");

  b.begin_edit_group();
  b.replace(TextPos{0, 0}, TextPos{0, 2}, "ONE");
  b.replace(TextPos{3, 0}, TextPos{3, 2}, "FOUR");
  b.insert(TextPos{1, 2}, "!");
  b.end_edit_group();
  CHECK_EQ(b.text(), std::string("ONE\nl2!\nl3\nFOUR"));

  b.replace(TextPos{2, 0}, TextPos{2, 2}, "THREE");
  CHECK_EQ(b.text(), std::string("ONE\nl2!\nTHREE\nFOUR"));

  b.undo();
  CHECK_EQ(b.text(), std::string("ONE\nl2!\nl3\nFOUR"));
  TextRange range;
  CHECK(b.undo(&range));
  CHECK_EQ(b.text(), std::string("l1\nl2\nl3\nl4"));
  CHECK_EQ(range.from, TextPos(0, 0));
  CHECK_EQ(range.to, TextPos(3, 2));
  CHECK(!b.can_undo());

  CHECK(b.redo(&range));
  CHECK_EQ(b.text(), std::string("ONE\nl2!\nl3\nFOUR"));
  CHECK_EQ(range.from, TextPos(0, 0));
  CHECK_EQ(range.to, TextPos(3, 4));
  CHECK(b.redo());
  CHECK_EQ(b.text(), std::string("ONE\nl2!\nTHREE\nFOUR"));
  CHECK(!b.can_redo());

  // Two back-to-back groups stay separate steps.
  b.begin_edit_group();
  b.insert(TextPos{0, 0}, "<");
  b.end_edit_group();
  b.begin_edit_group();
  b.insert(TextPos{0, 1}, ">");
  b.end_edit_group();
  CHECK_EQ(b.line(0), std::string_view("<>ONE"));
  b.undo();
  CHECK_EQ(b.line(0), std::string_view("<ONE"));
  b.undo();
  CHECK_EQ(b.line(0), std::string_view("ONE"));
}

TEST_CASE(text_buffer_new_edit_discards_redo_history) {
  TextBuffer b;
  b.load("abc");
  b.erase(TextPos{0, 0}, TextPos{0, 1});
  b.undo();
  CHECK(b.can_redo());
  b.insert(TextPos{0, 3}, "d");
  CHECK(!b.can_redo());
  CHECK_EQ(b.text(), std::string("abcd"));
  b.undo();
  CHECK_EQ(b.text(), std::string("abc"));
}

TEST_CASE(text_buffer_modified_state_tracks_the_saved_revision) {
  TextBuffer b;
  b.load("abc");
  CHECK(!b.is_modified());
  b.insert(TextPos{0, 3}, "d");
  CHECK(b.is_modified());
  b.mark_saved();
  CHECK(!b.is_modified());
  b.insert(TextPos{0, 4}, "e");
  CHECK(b.is_modified());
  b.undo();
  CHECK(!b.is_modified());
  b.redo();
  CHECK(b.is_modified());
  b.undo();
  b.undo();
  CHECK(b.is_modified());

  // Loading replaces the document: clean again, with nothing left to undo.
  b.load("fresh");
  CHECK(!b.is_modified());
  CHECK(!b.can_undo());
  CHECK(!b.can_redo());
}

TEST_CASE(text_buffer_notifies_listeners_about_changed_line_ranges) {
  TextBuffer b;
  std::vector<TextChange> changes;
  b.set_change_handler([&](const TextChange& c) { changes.push_back(c); });

  b.load("a\nb\nc");
  CHECK_EQ(changes.size(), 1u);
  CHECK_EQ(changes[0].lines_added, 3u);

  b.insert(TextPos{1, 1}, "\nX\nY");
  // "a\nb\nX\nY\nc": line 1 became three lines.
  CHECK_EQ(changes.size(), 2u);
  CHECK_EQ(changes[1].first_line, 1u);
  CHECK_EQ(changes[1].lines_removed, 1u);
  CHECK_EQ(changes[1].lines_added, 3u);

  b.erase(TextPos{0, 1}, TextPos{4, 0});
  // "ac": five lines became one.
  CHECK_EQ(changes.size(), 3u);
  CHECK_EQ(changes[2].first_line, 0u);
  CHECK_EQ(changes[2].lines_removed, 5u);
  CHECK_EQ(changes[2].lines_added, 1u);

  b.undo();
  CHECK_EQ(changes.size(), 4u);
  CHECK_EQ(changes[3].first_line, 0u);
  CHECK_EQ(changes[3].lines_removed, 1u);
  CHECK_EQ(changes[3].lines_added, 5u);
}

TEST_CASE(text_buffer_undo_history_is_bounded) {
  TextBuffer b;
  // Each "x " is its own step, so this far exceeds the step limit.
  for (int i = 0; i < 40000; ++i) type(b, "x ");
  CHECK_EQ(b.line(0).size(), 80000u);

  int undone = 0;
  while (b.undo()) ++undone;
  // Exactly the newest 20000 steps survived: 10000 "x " pairs, leaving 30000 behind.
  CHECK_EQ(undone, 20000);
  CHECK(!b.can_undo());
  CHECK_EQ(b.line_count(), 1u);
  CHECK_EQ(b.line(0).size(), 60000u);
}

TEST_CASE(text_buffer_handles_large_documents) {
  std::string source;
  for (int i = 0; i < 100000; ++i) {
    source += "line ";
    source += std::to_string(i);
    source += '\n';
  }
  TextBuffer b;
  b.load(source);
  CHECK_EQ(b.line_count(), 100001u);
  CHECK_EQ(b.line(50000), std::string_view("line 50000"));
  CHECK_EQ(b.pos_at(b.offset_of(TextPos{77777, 3})), TextPos(77777, 3));

  // Structural edits in the middle keep every line index consistent.
  b.insert(TextPos{50000, 4}, "INSERTED\nANOTHER\n");
  CHECK_EQ(b.line_count(), 100003u);
  CHECK_EQ(b.line(50000), std::string_view("lineINSERTED"));
  CHECK_EQ(b.line(50001), std::string_view("ANOTHER"));
  CHECK_EQ(b.line(50003), std::string_view("line 50001"));
  // (The very last line is the empty one after the final '\n'.)
  for (const size_t probe : {size_t(0), size_t(49999), size_t(50002), size_t(100001)}) {
    CHECK_EQ(b.pos_at(b.offset_of(TextPos{probe, 2})), TextPos(probe, 2));
  }
  b.undo();
  CHECK_EQ(b.text(), source);
  CHECK_EQ(b.pos_at(b.offset_of(TextPos{99999, 7})), TextPos(99999, 7));
}
