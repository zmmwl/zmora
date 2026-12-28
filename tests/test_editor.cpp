#include <string>

#include "editor.h"
#include "test_util.h"

using namespace zmora;

namespace {

// An editor on `text`, with what it holds put in short form for the checks.
struct Ed {
  EditorModel model;
  explicit Ed(std::string_view text) { model.load(text); }

  std::string text() const { return std::string(model.buffer().text()); }
  // The text of the caret's row as it is shown with the caret in it.
  std::string shown() const { return model.active_view().text; }
  void caret(size_t line, size_t col) { model.set_caret(TextPos(line, col)); }
  void end() { model.move_end(false); }
  void type(std::string_view text) { model.insert_text(text); }
};

std::string at(size_t line, size_t col) { return std::to_string(line) + ":" + std::to_string(col); }

// Caret, and when there is one the other end of the selection (anchor first).
std::string selection(const EditorModel& model) {
  const std::string caret = at(model.caret().line, model.caret().col);
  if (!model.has_selection()) return caret;
  return at(model.anchor().line, model.anchor().col) + "-" + caret;
}

const char* const kZh = "\xE4\xB8\xAD\xE6\x96\x87 \xE6\xB5\x8B\xE8\xAF\x95";  // two words and the space between

}  // namespace

TEST_CASE(editor_starts_empty) {
  CHECK_EQ(Ed("").text(), "");
  CHECK_EQ(selection(Ed("").model), "0:0");
  CHECK_EQ(Ed("").model.rows().size(), 1u);
  CHECK_EQ(Ed("").model.row_start(0), TextPos(0, 0));
  Ed loaded("abc");
  CHECK(!loaded.model.modified());
}

TEST_CASE(editor_typing_builds_a_document) {
  Ed ed("");
  ed.type("# Title");
  CHECK_EQ(ed.text(), "# Title");
  CHECK_EQ(selection(ed.model), "0:7");
  ed.model.enter();
  CHECK_EQ(ed.text(), "# Title\n");
  CHECK_EQ(selection(ed.model), "1:0");
  ed.type("Hello **world**");
  CHECK_EQ(ed.text(), "# Title\n\nHello **world**");
  // The caret is after the closing `**`, outside the construct: it stays rendered.
  CHECK_EQ(ed.shown(), "Hello world");
  ed.model.enter();
  ed.type("- a");
  CHECK_EQ(ed.text(), "# Title\n\nHello **world**\n\n- a");
  ed.model.enter();
  CHECK_EQ(ed.text(), "# Title\n\nHello **world**\n\n- a\n- ");
  ed.type("b");
  CHECK_EQ(ed.text(), "# Title\n\nHello **world**\n\n- a\n- b");
  CHECK_EQ(selection(ed.model), "5:3");
}

TEST_CASE(editor_caret_steps_in_and_out_of_constructs) {
  const char* source = "a **b** c";
  const char* rendered = "a b c";
  Ed ed(source);
  ed.model.move_right(false);
  ed.model.move_right(false);
  // Just before the hidden `**`: still outside the construct, which stays rendered.
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:2");
  // One more step enters it: the syntax shows, and inside the caret moves by character.
  ed.model.move_right(false);
  CHECK_EQ(ed.shown(), source);
  CHECK_EQ(selection(ed.model), "0:4");
  ed.model.move_right(false);
  CHECK_EQ(selection(ed.model), "0:5");
  ed.model.move_right(false);
  CHECK_EQ(selection(ed.model), "0:6");
  ed.model.move_right(false);
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:7");
  ed.end();
  CHECK_EQ(selection(ed.model), "0:9");
  ed.model.move_home(false);
  CHECK_EQ(selection(ed.model), "0:0");
  ed.end();
  // Left from after the construct: past its end, then inside it.
  ed.model.move_left(false);
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:8");
  ed.model.move_left(false);
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:7");
  ed.model.move_left(false);
  CHECK_EQ(ed.shown(), source);
  CHECK_EQ(selection(ed.model), "0:5");
  ed.model.move_left(false);
  CHECK_EQ(selection(ed.model), "0:4");
  ed.model.move_left(false);
  CHECK_EQ(ed.shown(), source);
  CHECK_EQ(selection(ed.model), "0:3");
  ed.model.move_left(false);
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:2");
  ed.model.move_left(false);
  CHECK_EQ(selection(ed.model), "0:1");
  // Backspace just outside a construct steps in instead of deleting.
  ed.caret(0, 7);
  ed.model.backspace();
  CHECK_EQ(ed.text(), source);
  CHECK_EQ(ed.shown(), source);
  CHECK_EQ(selection(ed.model), "0:5");
  ed.model.backspace();
  CHECK_EQ(ed.text(), "a **** c");
  CHECK_EQ(selection(ed.model), "0:4");
}

TEST_CASE(editor_links_show_their_target_at_the_caret) {
  const char* source = "x [label](/url \"title\") y";
  const char* rendered = "x label y";
  Ed ed(source);
  CHECK_EQ(ed.shown(), rendered);
  // A click where the hidden `[` is lands before the link text, outside it.
  ed.caret(0, 2);
  CHECK_EQ(selection(ed.model), "0:1");
  ed.model.move_right(false);
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:2");
  ed.model.move_right(false);
  CHECK_EQ(ed.shown(), source);
  CHECK_EQ(selection(ed.model), "0:3");
  for (int i = 0; i < 5; ++i) ed.model.move_right(false);
  CHECK_EQ(ed.shown(), source);
  CHECK_EQ(selection(ed.model), "0:8");
  // Past the end of the link the rest of the line is ordinary text again.
  ed.end();
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:25");
  ed.model.move_left(false);
  CHECK_EQ(selection(ed.model), "0:24");
  ed.model.move_left(false);
  CHECK_EQ(ed.shown(), rendered);
  CHECK_EQ(selection(ed.model), "0:23");
  // Left from outside the end steps just inside it.
  ed.model.move_left(false);
  CHECK_EQ(ed.shown(), source);
  CHECK_EQ(selection(ed.model), "0:8");
  // Typing inside the target edits it.
  ed.model.move_right(false);
  ed.model.move_right(false);
  CHECK_EQ(selection(ed.model), "0:10");
  ed.type("x");
  CHECK_EQ(ed.text(), "x [label](x/url \"title\") y");
}

TEST_CASE(editor_selection_deletes_across_rows_and_hidden_syntax) {
  Ed ed("a **b** c\n\ndef");
  CHECK_EQ(ed.model.view(0).text, "a b c");
  ed.model.set_selection(ed.model.position_at(0, 1), ed.model.position_at(0, 4));
  CHECK_EQ(selection(ed.model), "0:1-0:8");
  ed.model.backspace();
  CHECK_EQ(ed.text(), "ac\n\ndef");
  CHECK_EQ(selection(ed.model), "0:1");

  Ed rows("abc\n\ndef");
  rows.model.set_selection(TextPos(0, 1), TextPos(2, 1));
  CHECK_EQ(selection(rows.model), "0:1-2:1");
  rows.model.insert_text("X");
  CHECK_EQ(rows.text(), "aXef");
  CHECK_EQ(selection(rows.model), "0:2");
  // Shift+Left extends from the anchor; Right alone drops the selection.
  rows.model.move_left(true);
  CHECK_EQ(selection(rows.model), "0:2-0:1");
  rows.model.move_right(false);
  CHECK_EQ(selection(rows.model), "0:2");
  CHECK(!rows.model.has_selection());
}

TEST_CASE(editor_enter_splits_and_continues) {
  Ed split("hello world");
  split.caret(0, 5);
  split.model.enter();
  CHECK_EQ(split.text(), "hello\n\n world");
  CHECK_EQ(selection(split.model), "2:0");

  // At the end of a paragraph with a gap below, the new paragraph is the line after
  // the gap; typing into it makes the gap that keeps the next block apart.
  Ed at_end("hello\n\nworld");
  at_end.caret(0, 5);
  at_end.model.enter();
  CHECK_EQ(at_end.text(), "hello\n\n\nworld");
  CHECK_EQ(selection(at_end.model), "2:0");
  at_end.type("mid");
  CHECK_EQ(at_end.text(), "hello\n\nmid\n\nworld");

  Ed item("- hello world");
  item.caret(0, 8);
  item.model.enter();
  CHECK_EQ(item.text(), "- hello \n- world");
  item.caret(0, 8);
  item.model.enter();
  item.type("x");
  CHECK_EQ(item.text(), "- hello \n- x\n- world");

  Ed ordered("1. one");
  ordered.end();
  ordered.model.enter();
  ordered.type("two");
  ordered.model.enter();
  ordered.type("three");
  CHECK_EQ(ordered.text(), "1. one\n2. two\n3. three");

  Ed nested("- a\n  - b");
  nested.caret(1, 5);
  nested.model.enter();
  CHECK_EQ(nested.text(), "- a\n  - b\n  - ");

  Ed heading("## Headtail");
  heading.caret(0, 7);
  heading.model.enter();
  CHECK_EQ(heading.text(), "## Head\n\ntail");
  CHECK_EQ(selection(heading.model), "2:0");
}

TEST_CASE(editor_enter_in_quotes) {
  // In a quote Enter starts a paragraph of the quote: a line of bare markers, then the
  // new line. Enter on an empty one leaves the quote.
  Ed quote("> hello");
  quote.end();
  quote.model.enter();
  CHECK_EQ(quote.text(), "> hello\n>\n> ");
  CHECK_EQ(selection(quote.model), "2:2");
  quote.type("world");
  const std::string typed = "> hello\n>\n> world";
  CHECK_EQ(quote.text(), typed);
  quote.model.enter();
  CHECK_EQ(quote.text(), typed + "\n>\n> ");
  quote.model.enter();
  CHECK_EQ(quote.text(), typed + "\n");
  CHECK_EQ(selection(quote.model), "3:0");
  quote.type("after");
  CHECK_EQ(quote.text(), typed + "\n\nafter");

  Ed nested("> > deep");
  nested.end();
  nested.model.enter();
  CHECK_EQ(nested.text(), "> > deep\n> >\n> > ");

  Ed in_item("- > hello world");
  in_item.end();
  in_item.model.enter();
  CHECK_EQ(in_item.text(), "- > hello world\n  >\n  > ");

  // Written by hand: the last of the bare marker lines is the quote's empty paragraph.
  Ed written("> a\n>\n> \n>\n> b\n");
  written.model.set_caret(TextPos(3, 1));
  CHECK_EQ(written.shown(), "");
  written.type("mid");
  CHECK_EQ(written.text(), "> a\n>\n> \n> mid\n> b\n");
}

TEST_CASE(editor_enter_leaves_empty_containers) {
  Ed list("- a");
  list.end();
  list.model.enter();
  list.model.enter();
  CHECK_EQ(list.text(), "- a\n");
  list.type("b");
  CHECK_EQ(list.text(), "- a\n\nb");

  Ed quote("> a");
  quote.end();
  quote.model.enter();
  CHECK_EQ(quote.text(), "> a\n>\n> ");
  quote.model.enter();
  CHECK_EQ(quote.text(), "> a\n");
  quote.type("b");
  CHECK_EQ(quote.text(), "> a\n\nb");
}

TEST_CASE(editor_backspace_joins) {
  Ed plain("abc\n\ndef");
  plain.caret(2, 0);
  plain.model.backspace();
  CHECK_EQ(plain.text(), "abcdef");
  CHECK_EQ(selection(plain.model), "0:3");

  Ed into_heading("abc\n\n# H");
  into_heading.caret(2, 2);
  into_heading.model.backspace();
  CHECK_EQ(into_heading.text(), "abcH");

  // Joining a first list item takes its marker with it.
  Ed item("abc\n\n- item");
  item.caret(2, 2);
  item.model.backspace();
  CHECK_EQ(item.text(), "abcitem");
  CHECK_EQ(selection(item.model), "0:3");

  Ed quote("> quote");
  quote.caret(0, 2);
  quote.model.backspace();
  CHECK_EQ(quote.text(), "quote");

  Ed empty("- a\n- ");
  empty.model.set_caret(TextPos(1, 2));
  empty.model.backspace();
  CHECK_EQ(empty.text(), "- a\n");

  // Into an empty paragraph above, the row moves up as plain text.
  Ed above("abc\n\n\n# H");
  above.caret(3, 2);
  above.model.backspace();
  CHECK_EQ(above.text(), "abc\n\nH");
  CHECK_EQ(selection(above.model), "2:0");

  Ed character("ab|c");
  character.caret(0, 2);
  character.model.backspace();
  CHECK_EQ(character.text(), "a|c");
  CHECK_EQ(selection(character.model), "0:1");
}

TEST_CASE(editor_backspace_takes_the_markers_when_nothing_precedes) {
  Ed item("- item");
  item.caret(0, 2);
  item.model.backspace();
  CHECK_EQ(item.text(), "item");
  CHECK_EQ(selection(item.model), "0:0");

  Ed heading("# H");
  heading.caret(0, 2);
  heading.model.backspace();
  CHECK_EQ(heading.text(), "H");
  CHECK_EQ(selection(heading.model), "0:0");

  // A setext heading is made by the line under it.
  Ed setext("H\n===");
  setext.caret(0, 0);
  setext.model.backspace();
  CHECK_EQ(setext.text(), "H");
  CHECK_EQ(selection(setext.model), "0:0");

  Ed note("[^a]: note");
  note.caret(0, 6);
  note.model.backspace();
  CHECK_EQ(note.text(), "note");
}

TEST_CASE(editor_empty_paragraphs_are_blank_lines) {
  // One empty paragraph is one blank line, and Enter makes one more.
  Ed typed("abc");
  typed.end();
  typed.model.enter();
  CHECK_EQ(typed.text(), "abc\n");
  typed.model.enter();
  CHECK_EQ(typed.text(), "abc\n\n");
  CHECK_EQ(selection(typed.model), "2:0");
  typed.model.enter();
  CHECK_EQ(typed.text(), "abc\n\n\n");
  CHECK_EQ(selection(typed.model), "3:0");
  // Backspace takes the paragraph; the caret is where it joined the row above.
  typed.model.backspace();
  CHECK_EQ(typed.text(), "abc\n\n");
  CHECK_EQ(selection(typed.model), "2:0");
  typed.model.backspace();
  CHECK_EQ(typed.text(), "abc\n");
  CHECK_EQ(selection(typed.model), "0:3");

  Ed blank("abc\n\n\n\ndef");
  blank.model.set_caret(TextPos(2, 0));
  blank.model.backspace();
  CHECK_EQ(blank.text(), "abc\n\n\ndef");
  CHECK_EQ(selection(blank.model), "0:3");

  // Delete takes it too; the caret is where it joined the row below.
  Ed forwards("abc\n\n\n\ndef");
  forwards.model.set_caret(TextPos(2, 0));
  forwards.model.delete_forward();
  CHECK_EQ(forwards.text(), "abc\n\n\ndef");
  CHECK_EQ(selection(forwards.model), "2:0");
  Ed to_block("abc\n\n\n\ndef");
  to_block.model.set_caret(TextPos(3, 0));
  to_block.model.delete_forward();
  CHECK_EQ(to_block.text(), "abc\n\n\ndef");
  CHECK_EQ(selection(to_block.model), "3:0");

  // The first paragraph of a document has nothing above to join.
  Ed top("\n\nabc");
  top.model.set_caret(TextPos(1, 0));
  top.model.backspace();
  CHECK_EQ(top.text(), "\nabc");
  CHECK_EQ(selection(top.model), "1:0");
}

TEST_CASE(editor_paragraph_past_the_end_of_the_text) {
  // Nothing follows a block: Backspace has nothing to take, and goes back to its end.
  Ed end("abc\n");
  end.model.set_caret(TextPos(1, 0));
  end.model.backspace();
  CHECK_EQ(end.text(), "abc\n");
  CHECK_EQ(selection(end.model), "0:3");

  Ed fenced("```\ncode\n");
  fenced.model.set_caret(TextPos(2, 0));
  fenced.type("x");
  CHECK_EQ(fenced.text(), "```\ncode\n```\nx");

  // The paragraph takes its separator only as long as the text has no line for it.
  Ed pasted_end("abc\n");
  pasted_end.model.set_caret(TextPos(1, 0));
  pasted_end.model.enter();
  CHECK_EQ(pasted_end.text(), "abc\n\n");
  pasted_end.type("x");
  CHECK_EQ(pasted_end.text(), "abc\n\nx");

  // The paragraph below a closed block shares the block's last line in the text; the
  // row is what tells them apart.
  Ed after_code("```\ncode\n```");
  CHECK_EQ(after_code.model.rows().size(), 2u);
  after_code.model.place_caret(1, 0, false);
  CHECK_EQ(after_code.model.caret_row(), 1u);
  after_code.type("x");
  CHECK_EQ(after_code.text(), "```\ncode\n```\n\nx");

  // A fence just opened has its line below added by the first thing typed.
  Ed open("```\n");
  CHECK_EQ(selection(open.model), "0:3");
  open.type("code");
  CHECK_EQ(open.text(), "```\ncode\n");

  // An indented code block cannot hold an empty line: Enter leaves it.
  Ed indented("    a");
  indented.end();
  indented.model.enter();
  CHECK_EQ(indented.text(), "    a\n");
  indented.type("x");
  CHECK_EQ(indented.text(), "    a\n\nx");

  // A fenced one can.
  Ed code("```\na\n```");
  code.caret(1, 1);
  code.model.enter();
  code.type("b");
  CHECK_EQ(code.text(), "```\na\nb\n```");
}

TEST_CASE(editor_delete_forward_joins) {
  Ed plain("abc|def");
  plain.caret(0, 3);
  plain.model.delete_forward();
  CHECK_EQ(plain.text(), "abcdef");
  Ed rows("abc\n\ndef");
  rows.end();
  rows.model.delete_forward();
  CHECK_EQ(rows.text(), "abcdef");
  CHECK_EQ(selection(rows.model), "0:3");
  Ed item("abc\n\n- ");
  item.end();
  item.model.delete_forward();
  CHECK_EQ(item.text(), "abc");

  // An empty paragraph goes alone; the caret stays with the row it is in.
  Ed blank("abc\n\n\n\ndef");
  blank.end();
  blank.model.delete_forward();
  CHECK_EQ(blank.text(), "abc\n\n\ndef");
  CHECK_EQ(selection(blank.model), "0:3");
  blank.model.delete_forward();
  CHECK_EQ(blank.text(), "abc\n\ndef");
  blank.model.delete_forward();
  CHECK_EQ(blank.text(), "abcdef");

  // Just before a construct: step in instead of deleting.
  Ed construct("a **b** c");
  construct.caret(0, 1);
  construct.model.move_right(false);
  construct.model.delete_forward();
  CHECK_EQ(construct.text(), "a **b** c");
  CHECK_EQ(construct.shown(), "a **b** c");
  CHECK_EQ(selection(construct.model), "0:4");
}

TEST_CASE(editor_undo_and_redo) {
  Ed ed("");
  ed.type("ab");
  ed.model.enter();
  ed.type("c");
  CHECK_EQ(ed.text(), "ab\n\nc");
  ed.model.undo();
  CHECK_EQ(ed.text(), "ab\n");
  ed.model.undo();
  CHECK_EQ(ed.text(), "ab");
  ed.model.redo();
  CHECK_EQ(ed.text(), "ab\n");
  ed.model.redo();
  CHECK_EQ(ed.text(), "ab\n\nc");
  // A deletion of its own comes back with what it took.
  ed.model.set_selection(TextPos(0, 0), TextPos(2, 1));
  ed.model.backspace();
  CHECK_EQ(ed.text(), "");
  ed.model.undo();
  CHECK_EQ(ed.text(), "ab\n\nc");
  CHECK(ed.model.modified());
  ed.model.mark_saved();
  CHECK(!ed.model.modified());
}

TEST_CASE(editor_word_movement_and_deletion) {
  // Words are runs of letters and digits; every punctuation mark is one of its own.
  Ed ed("one two, three");
  for (const char* expected : {"0:3", "0:7", "0:8", "0:14"}) {
    ed.model.move_word(true, false);
    CHECK_EQ(selection(ed.model), expected);
  }
  for (const char* expected : {"0:9", "0:7", "0:4", "0:0"}) {
    ed.model.move_word(false, false);
    CHECK_EQ(selection(ed.model), expected);
  }
  ed.caret(0, 14);
  ed.model.delete_word(false);
  CHECK_EQ(ed.text(), "one two, ");
  ed.model.delete_word(false);  // the comma with the space after it
  CHECK_EQ(ed.text(), "one two");
  ed.model.delete_word(false);
  CHECK_EQ(ed.text(), "one ");
  ed.model.delete_word(false);
  CHECK_EQ(ed.text(), "");
  Ed start("one two");
  start.model.delete_word(true);
  CHECK_EQ(start.text(), " two");

  // A script that puts no spaces between words: one character is one step.
  Ed zh(kZh);
  zh.model.move_right(false);
  CHECK_EQ(selection(zh.model), "0:3");
  zh.model.move_right(false);
  CHECK_EQ(selection(zh.model), "0:6");
  zh.model.move_word(true, false);
  CHECK_EQ(selection(zh.model), "0:10");
  zh.model.move_word(true, false);
  CHECK_EQ(selection(zh.model), "0:13");
  zh.model.move_word(false, false);
  CHECK_EQ(selection(zh.model), "0:10");
  zh.model.move_left(false);
  CHECK_EQ(selection(zh.model), "0:7");
}

TEST_CASE(editor_selects_word_row_and_all) {
  Ed ed("one two, three\n\nlast");
  ed.caret(0, 5);
  ed.model.select_word();
  CHECK_EQ(selection(ed.model), "0:4-0:7");
  ed.caret(2, 1);
  ed.model.select_row();
  CHECK_EQ(selection(ed.model), "2:0-2:4");
  ed.model.select_all();
  CHECK_EQ(selection(ed.model), "0:0-2:4");
  ed.model.backspace();
  CHECK_EQ(ed.text(), "");

  // At the start of a word the word is taken, not the punctuation before it.
  Ed hidden("a **b** c");
  hidden.caret(0, 3);
  hidden.model.select_word();
  CHECK_EQ(selection(hidden.model), "0:4-0:5");
  Ed edge("one two");
  edge.model.move_end(false);
  edge.model.select_word();
  CHECK_EQ(selection(edge.model), "0:4-0:7");
  // A script without spaces: the character the caret is in front of.
  Ed zh(kZh);
  zh.model.move_right(false);
  zh.model.select_word();
  CHECK_EQ(selection(zh.model), "0:3-0:6");

  // Rows that hold no caret are left out; what is between them is not.
  Ed rule("***\n\nabc\n\n***\n");
  rule.model.select_all();
  CHECK_EQ(selection(rule.model), "2:0-5:0");
}

TEST_CASE(editor_tab_indents_list_items) {
  Ed ed("- a");
  ed.caret(0, 2);
  ed.model.tab(false);
  CHECK_EQ(ed.text(), "  - a");
  CHECK_EQ(selection(ed.model), "0:4");
  ed.model.tab(true);
  CHECK_EQ(ed.text(), "- a");
  CHECK_EQ(selection(ed.model), "0:2");
  Ed empty("- a\n- ");
  empty.model.set_caret(TextPos(1, 2));
  empty.model.tab(false);
  CHECK_EQ(empty.text(), "- a\n  - ");
  CHECK_EQ(selection(empty.model), "1:4");
}

TEST_CASE(editor_rows_map_to_the_source) {
  Ed ed("# H\n\na **b** c\n\n- item\n");
  CHECK_EQ(ed.model.view(0).text, "H");
  CHECK_EQ(ed.model.view(1).text, "a b c");
  CHECK_EQ(ed.model.view(2).text, "item");
  CHECK_EQ(ed.model.row_start(1), TextPos(2, 0));
  CHECK_EQ(ed.model.row_end(1), TextPos(2, 9));
  CHECK_EQ(ed.model.position_at(1, 2), TextPos(2, 4));
  CHECK_EQ(ed.model.position_at(1, 3), TextPos(2, 7));
  CHECK_EQ(ed.model.position_at(1, 4), TextPos(2, 8));
  // A position inside hidden syntax lands on the nearer shown boundary, and on the one
  // before when both are as near.
  ed.caret(2, 2);
  CHECK_EQ(selection(ed.model), "2:1");
  ed.caret(0, 0);  // from another row, where the syntax is hidden
  ed.caret(2, 3);
  CHECK_EQ(selection(ed.model), "2:4");
  ed.caret(0, 0);
  ed.caret(2, 5);
  CHECK_EQ(selection(ed.model), "2:4");
  ed.caret(0, 0);
  ed.caret(2, 6);
  CHECK_EQ(selection(ed.model), "2:7");
  // With the caret in a construct its syntax is shown, and every position in the row is
  // where it is.
  ed.caret(2, 3);
  ed.caret(2, 5);
  CHECK_EQ(selection(ed.model), "2:5");
  ed.caret(2, 6);
  CHECK_EQ(selection(ed.model), "2:6");
  // What a row shows with the caret in it is what positions placed in it mean.
  ed.caret(2, 4);
  CHECK_EQ(ed.shown(), "a **b** c");
  ed.model.place_caret(1, 4, false);  // in the source: between `**` and b
  CHECK_EQ(selection(ed.model), "2:4");
  ed.caret(2, 1);
  CHECK_EQ(ed.shown(), "a b c");
  ed.model.place_caret(1, 2, false);  // as shown: just before b
  CHECK_EQ(selection(ed.model), "2:4");
  CHECK_EQ(ed.shown(), "a **b** c");
  // Out of the row at either end: into the rows around it.
  ed.end();
  ed.model.move_right(false);
  CHECK_EQ(selection(ed.model), "4:2");
  ed.model.move_left(false);
  ed.model.move_left(false);
  CHECK_EQ(selection(ed.model), "2:8");
  // A row that holds no caret passes it on to the row below.
  Ed rule("abc\n\n---\n");
  rule.model.place_caret(1, 0, false);
  CHECK_EQ(selection(rule.model), "3:0");
}

TEST_CASE(editor_text_with_line_breaks) {
  Ed ed("");
  ed.type("a\nb");
  CHECK_EQ(ed.text(), "a\n\nb");
  CHECK_EQ(selection(ed.model), "2:1");
  Ed pasted("one two");
  pasted.caret(0, 3);
  pasted.type("X\nY");
  CHECK_EQ(pasted.text(), "oneX\n\nY two");
}
