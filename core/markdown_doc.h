#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "md_parser.h"
#include "text_buffer.h"

namespace zmora {

enum class RowKind : uint8_t {
  Paragraph,
  Heading,
  Code,
  Math,
  FrontMatter,
  Html,
  Table,
  Toc,
  Rule,  // a thematic break: drawn as a line, holds no text
  // An empty paragraph: a blank line of its own.
  Empty,
  // A list item or a block quote without content yet. It still has to be editable.
  EmptyItem,
  EmptyQuote,
};

// One unit of the text the editor draws: a block's text together with what lies around
// it (the list it is in, the quote it is quoted by).
struct Row {
  const Block* block = nullptr;  // null for an empty paragraph
  size_t line = 0;               // source line the row stands on
  RowKind kind = RowKind::Paragraph;
  uint8_t heading_level = 0;
  uint8_t indent = 0;  // list levels and quotes around the block

  // The innermost list item around the block, if any.
  const Block* item = nullptr;
  const Block* list = nullptr;
  uint32_t number = 0;  // what an ordered item is numbered

  bool item_start = false;  // this row is where that item begins

  // Bookkeeping of the walk that builds the rows; not meaningful afterwards.
  bool first_item = false;

  const Block* quote = nullptr;  // innermost block quote around the block, if any
  bool quote_start = false;  // this row is where that quote begins
  bool first_quote = false;
  AlertKind alert = AlertKind::None;

  const Block* footnote = nullptr;  // the footnote definition this row begins, if any

  // An empty paragraph on a line that holds the markers of a block quote and nothing
  // else ("> " or ">"). Enter and Backspace leave the quote from there.
  bool quote_line = false;
  // Typing into this row has to put a space down first, as after a bare ">".
  bool pad = false;
  // An empty paragraph that stands past the end of the text: the text has no line for
  // it yet. Typing there first separates it from what precedes it.
  bool virtual_end = false;
};

// A Markdown document being edited: the text, its parse, and the rows the editor draws.
class MarkdownDocument {
 public:
  explicit MarkdownDocument(const TextBuffer& buffer);

  // Parses the text again and rebuilds the rows. Call after every change to the text.
  void refresh();

  const Document& parse() const { return doc_; }
  const std::vector<Row>& rows() const { return rows_; }

  // The row that a caret on source line `line` belongs to: the row whose block or blank
  // line it is, else the row that follows, else the last one.
  size_t row_at_line(size_t line) const;

  // Where a caret at the start of `row` is in the source: for an empty list item or
  // quote the end of its marker line, for a block the start of its text.
  TextPos start_of(const Row& row) const;

  // What has to be inserted before anything typed at the start of `row`. Nothing, except
  // into the empty paragraph past the end of the text.
  std::string separator_before(const Row& row) const;

 private:
  void add(const Row& row, size_t first_line, size_t last_line);
  void add_empty_rows();
  void walk(Block* block, Row state, uint32_t number);

  const TextBuffer& buffer_;
  Document doc_;
  std::vector<Row> rows_;
  // Row that a caret on a line belongs to; one past the last row for lines nobody owns.
  std::vector<size_t> row_of_line_;
};

}  // namespace zmora
