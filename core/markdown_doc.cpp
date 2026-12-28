#include "markdown_doc.h"

#include <algorithm>

namespace zmora {

namespace {

constexpr size_t kNoRow = static_cast<size_t>(-1);

bool is_blank(std::string_view line) {
  for (const char c : line) {
    if (c != ' ' && c != '\t') return false;
  }
  return true;
}

RowKind kind_of(const Block& block) {
  switch (block.type) {
    case BlockType::Heading: return RowKind::Heading;
    case BlockType::CodeBlock: return RowKind::Code;
    case BlockType::MathBlock: return RowKind::Math;
    case BlockType::FrontMatter: return RowKind::FrontMatter;
    case BlockType::HtmlBlock: return RowKind::Html;
    case BlockType::Table: return RowKind::Table;
    case BlockType::Toc: return RowKind::Toc;
    case BlockType::ThematicBreak: return RowKind::Rule;
    default: return RowKind::Paragraph;
  }
}

}  // namespace

MarkdownDocument::MarkdownDocument(const TextBuffer& buffer) : buffer_(buffer) { refresh(); }

void MarkdownDocument::refresh() {
  doc_ = parse_markdown(buffer_);
  rows_.clear();
  row_of_line_.assign(buffer_.line_count(), kNoRow);
  walk(doc_.root, Row(), 0);
  add_empty_rows();
}

void MarkdownDocument::add(const Row& row, size_t first_line, size_t last_line) {
  const size_t index = rows_.size();
  rows_.push_back(row);
  first_line = std::min(first_line, row_of_line_.size());
  for (size_t line = first_line; line < std::min(last_line, row_of_line_.size()); ++line) {
    if (row_of_line_[line] == kNoRow) row_of_line_[line] = index;
  }
}

// `number`: the ordinal of the list item being walked, if one is.
void MarkdownDocument::walk(Block* block, Row state, uint32_t number) {
  // The first row added in a container begins it; whatever encloses that is begun by
  // the same row only when the container is itself the first thing in it.
  const auto add_row = [&](Row& row) {
    row.item_start = state.first_item && state.item != nullptr;
    row.quote_start = state.first_quote && state.quote != nullptr;
    row.alert = row.quote_start ? state.quote->alert : AlertKind::None;
    row.item = state.item;
    row.list = state.list;
    row.number = state.number;
    row.quote = state.quote;
    row.footnote = state.footnote;
    row.indent = state.indent;
    add(row, row.block->line_start, row.block->line_end);
  };
  const auto after_first = [&]() {
    state.first_item = false;
    state.first_quote = false;
    state.footnote = nullptr;
  };

  switch (block->type) {
    case BlockType::Document:
      for (Block* child = block->first_child; child; child = child->next, after_first()) walk(child, state, 0);
      break;

    case BlockType::Blockquote: {
      ++state.indent;
      state.quote = block;
      state.first_quote = true;
      if (!block->first_child) {
        Row row;
        row.block = block;
        row.line = block->line_start;
        row.kind = RowKind::EmptyQuote;
        add_row(row);
        break;
      }
      for (Block* child = block->first_child; child; child = child->next, after_first()) walk(child, state, 0);
      break;
    }

    case BlockType::List: {
      uint32_t index = 0;
      for (Block* child = block->first_child; child; child = child->next, after_first(), ++index) {
        walk(child, state, block->start_number + index);
      }
      break;
    }

    case BlockType::ListItem: {
      ++state.indent;
      state.item = block;
      state.list = block->parent;
      state.number = number;
      state.first_item = true;
      if (!block->first_child) {
        Row row;
        row.block = block;
        row.line = block->line_start;
        row.kind = RowKind::EmptyItem;
        add_row(row);
        break;
      }
      for (Block* child = block->first_child; child; child = child->next, after_first()) walk(child, state, number);
      break;
    }

    case BlockType::FootnoteDef: {
      ++state.indent;
      state.footnote = block;
      for (Block* child = block->first_child; child; child = child->next, after_first()) walk(child, state, 0);
      break;
    }

    default: {
      Row row;
      row.block = block;
      row.line = block->line_start;
      row.kind = kind_of(*block);
      row.heading_level = block->heading_level;
      add_row(row);
      break;
    }
  }
}

// How a line that no block owns looks.
enum class Spare { Text, Blank, QuoteMarkers };

Spare spare_kind(std::string_view line) {
  bool marker = false;
  size_t at = 0;
  while (at < line.size()) {
    const char c = line[at];
    if (c == ' ' || c == '\t') {
      ++at;
    } else if (c == '>') {
      marker = true;
      ++at;
    } else {
      return Spare::Text;
    }
  }
  return marker ? Spare::QuoteMarkers : Spare::Blank;
}

// Of the blank lines between two blocks, all but the first are empty paragraphs: the
// one before an empty paragraph is the gap that keeps it apart from the block above,
// and whatever is typed into the paragraph adds the gap below it. At the end of the
// text the last line counts as a blank one, so one line break is a paragraph to type
// in only once a second is there. A single blank line is just the gap between two
// blocks. A line of quote markers works the same way inside a block quote: two of
// them in a row end with an empty paragraph of the quote. The document always ends
// with a place to type a paragraph.
void MarkdownDocument::add_empty_rows() {
  const size_t line_count = row_of_line_.size();
  std::vector<Row> empties;
  for (size_t line = 0; line < line_count;) {
    if (row_of_line_[line] != kNoRow || spare_kind(buffer_.line(line)) == Spare::Text) {
      ++line;
      continue;
    }
    const Spare kind = spare_kind(buffer_.line(line));
    size_t end = line;
    while (end < line_count && row_of_line_[end] == kNoRow && spare_kind(buffer_.line(end)) == kind) ++end;
    if (kind == Spare::Blank) {
      for (size_t at = line + 1; at < end; ++at) {
        Row row;
        row.line = at;
        row.kind = RowKind::Empty;
        empties.push_back(row);
      }
    } else if (end - line >= 2) {
      Row row;
      row.line = end - 1;
      row.kind = RowKind::Empty;
      row.quote_line = true;
      const std::string_view text = buffer_.line(row.line);
      row.pad = text.empty() || text.back() == '>';
      empties.push_back(row);
    }
    line = end;
  }

  // Leaf rows and empty paragraphs are each in line order; merge them.
  std::vector<Row> merged;
  merged.reserve(rows_.size() + empties.size());
  size_t leaves = 0;
  size_t blanks = 0;
  while (leaves < rows_.size() || blanks < empties.size()) {
    if (blanks == empties.size() || (leaves < rows_.size() && rows_[leaves].line <= empties[blanks].line)) {
      merged.push_back(rows_[leaves++]);
    } else {
      merged.push_back(empties[blanks++]);
    }
  }
  rows_.swap(merged);

  if (rows_.empty()) {
    // Nothing but a blank line: it is the one paragraph of the document.
    Row row;
    row.kind = RowKind::Empty;
    rows_.push_back(row);
  } else {
    // An empty paragraph on either of the last two lines is where the text already
    // ends; anything else needs one more, which the text does not hold yet.
    const Row& last = rows_.back();
    const bool ends_empty = last.kind == RowKind::Empty && last.block == nullptr && last.line + 2 >= line_count;
    if (!ends_empty) {
      Row row;
      row.line = line_count > 0 ? line_count - 1 : 0;
      row.kind = RowKind::Empty;
      row.virtual_end = true;
      rows_.push_back(row);
    }
  }

  std::fill(row_of_line_.begin(), row_of_line_.end(), kNoRow);
  for (size_t index = 0; index < rows_.size(); ++index) {
    const Row& row = rows_[index];
    if (row.block) {
      const size_t end = std::min(row.block->line_end, line_count);
      for (size_t line = std::min(row.block->line_start, end); line < end; ++line) row_of_line_[line] = index;
    } else if (!row.virtual_end) {
      // The paragraph past the end of the text claims nothing: its line is the last one
      // of the text, which may belong to a block.
      row_of_line_[std::min(row.line, line_count - 1)] = index;
    }
  }
  // Lines nobody owns belong to the row that follows them, or to the last one.
  size_t next = rows_.size();
  for (size_t line = line_count; line-- > 0;) {
    if (row_of_line_[line] == kNoRow) row_of_line_[line] = next;
    else next = row_of_line_[line];
  }
}

size_t MarkdownDocument::row_at_line(size_t line) const {
  if (row_of_line_.empty()) return 0;
  return std::min(row_of_line_[std::min(line, row_of_line_.size() - 1)], rows_.size() - 1);
}

TextPos MarkdownDocument::start_of(const Row& row) const {
  const size_t last_line = buffer_.line_count() - 1;
  if (row.block && row.kind != RowKind::EmptyItem && row.kind != RowKind::EmptyQuote) {
    return row.kind == RowKind::Table ? TextPos(row.block->line_start, 0) : doc_.content_pos(*row.block, 0);
  }
  const size_t line = row.block ? std::min(row.block->line_start, last_line)
                                : (row.virtual_end ? last_line : std::min(row.line, last_line));
  // An empty paragraph on a blank line is typed into from its first column; one on a
  // line of quote markers, and everything without a line of its own, from the end.
  const bool from_start = !row.block && !row.virtual_end && !row.quote_line;
  return TextPos(line, from_start ? 0 : buffer_.line(line).size());
}

std::string MarkdownDocument::separator_before(const Row& row) const {
  if (row.pad) return " ";
  if (!row.virtual_end || rows_.size() < 2) return std::string();
  // A blank line before the new paragraph is what keeps it out of the block above it.
  const size_t last_line = buffer_.line_count() - 1;
  std::string separator = is_blank(buffer_.line(last_line)) ? "\n" : "\n\n";
  // A fence that was never closed has to be closed first, or it would swallow the text.
  const Row& last = rows_[rows_.size() - 2];
  if (last.block && last.kind == RowKind::Code && last.block->fenced && !last.block->closed) {
    separator.insert(0, last.block->fence_length, last.block->fence_char);
  } else if (last.block && last.kind == RowKind::Math && !last.block->closed) {
    separator.insert(0, "$$");
  }
  return separator;
}

}  // namespace zmora
