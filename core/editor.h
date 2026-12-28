#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "markdown_doc.h"
#include "md_view.h"
#include "text_buffer.h"

namespace zmora {

// The document as the user edits it: the text, its rows, the caret and the selection,
// and the edits a keyboard asks for. Nothing here knows about pixels. Where the text is
// drawn decides vertical movement and tells the model where to put the caret.
class EditorModel {
 public:
  EditorModel();

  // Replaces everything; nothing of the history survives.
  void load(std::string_view text);

  const TextBuffer& buffer() const { return buffer_; }
  const MarkdownDocument& document() const { return doc_; }
  const std::vector<Row>& rows() const { return doc_.rows(); }
  bool modified() const { return buffer_.is_modified(); }
  void mark_saved() { buffer_.mark_saved(); }

  TextPos caret() const { return caret_; }
  TextPos anchor() const { return anchor_; }
  bool has_selection() const { return anchor_ != caret_; }
  size_t caret_row() const { return caret_row_; }

  // The caret can stand in this row.
  static bool holds_caret(const Row& row);

  // What the caret's row shows with the caret in it: the syntax of the construct around
  // the caret is part of the text.
  const BlockView& active_view() const;

  // What a row shows when the caret is elsewhere, and the source position of a shown
  // byte boundary of it.
  const BlockView& view(size_t row) const;
  TextPos position_at(size_t row, size_t display) const;
  // First and last caret position of a row.
  TextPos row_start(size_t row) const;
  TextPos row_end(size_t row) const;

  // Puts the caret at `pos`, on the nearest position a row can hold, and drops the
  // selection. `move_to` keeps the anchor when `extend` is set.
  void set_caret(TextPos pos);
  void move_to(TextPos pos, bool extend);
  void set_selection(TextPos anchor, TextPos caret);
  // Puts the caret at the shown position `display` of `row`: where a click, or a move
  // from another row, lands. A row that holds no caret passes it on to the row below.
  void place_caret(size_t row, size_t display, bool extend);

  // Editing. Each call is one undo step, unless it continues the one before.
  void insert_text(std::string_view text);
  void enter();
  void backspace();
  void delete_forward();
  void delete_word(bool forward);
  void tab(bool backwards);
  void undo();
  void redo();

  // Movement in the text the caret's row shows. Syntax the row hides is stepped over,
  // except that entering a construct stops just inside it and shows its syntax.
  void move_left(bool extend);
  void move_right(bool extend);
  void move_home(bool extend);
  void move_end(bool extend);
  void move_word(bool forward, bool extend);
  // Selections a mouse makes: the word around the caret, its row, the whole document.
  void select_word();
  void select_row();
  void select_all();

 private:
  struct Place {
    const Row* row = nullptr;
    const Block* block = nullptr;  // the block whose text the row shows, if any
    uint32_t content = 0;          // the caret's offset in that text
  };

  Place place() const;
  TextPos content_source(const Row& row, size_t content) const;
  BlockView build_view(const Row& row, uint32_t focus) const;
  // Content offsets the caret can move to, with the ones inside syntax that is hidden
  // marked; `inner` receives just those.
  void caret_stops(std::vector<uint32_t>& stops, std::vector<uint32_t>& inner) const;
  void put(TextPos pos, bool extend, bool snap);
  TextPos snapped(TextPos pos) const;
  size_t caret_row_at_line(size_t line) const;

  void changed(TextPos caret);
  void edit(TextPos from, TextPos to, std::string_view text, TextPos caret);
  void insert_at_caret(std::string_view text);
  void delete_selection();
  void leave_container(const Row& row);
  void leave_quote(const Row& row);
  std::string container_prefix(const Row& row) const;
  void join_with_previous();
  void join_next();
  TextRange empty_paragraph_range(const Row& row) const;
  void remove_empty_paragraph(const Row& row, bool forwards);
  void go_to_row(size_t row, bool last, bool extend);

  TextBuffer buffer_;
  MarkdownDocument doc_;
  TextPos caret_;
  TextPos anchor_;
  size_t caret_row_ = 0;

  // Built on demand; thrown away whenever the text changes.
  mutable std::vector<BlockView> views_;
  mutable std::vector<char> view_built_;
  mutable BlockView active_;
  mutable bool active_built_ = false;
};

}  // namespace zmora
