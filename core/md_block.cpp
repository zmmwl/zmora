#include <algorithm>
#include <cstring>

#include "md_parse_impl.h"
#include "utf8.h"

namespace zmora::md {
namespace {

constexpr size_t kNpos = std::string::npos;
constexpr size_t kCodeIndent = 4;
constexpr size_t kMaxNesting = 100;

inline bool is_space_or_tab(char c) { return c == ' ' || c == '\t'; }
inline bool is_digit(char c) { return c >= '0' && c <= '9'; }
inline char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
  }
  return true;
}

std::string_view trim(std::string_view s) {
  size_t begin = 0;
  size_t end = s.size();
  while (begin < end && is_space_or_tab(s[begin])) ++begin;
  while (end > begin && is_space_or_tab(s[end - 1])) --end;
  return s.substr(begin, end - begin);
}

// Number of `c` characters starting at `pos`.
size_t run_of(std::string_view s, size_t pos, char c) {
  size_t end = pos;
  while (end < s.size() && s[end] == c) ++end;
  return end - pos;
}

bool only_blanks(std::string_view s, size_t pos) {
  for (size_t i = pos; i < s.size(); ++i) {
    if (!is_space_or_tab(s[i])) return false;
  }
  return true;
}

AlertKind alert_kind(std::string_view text) {
  if (iequals(text, "[!NOTE]")) return AlertKind::Note;
  if (iequals(text, "[!TIP]")) return AlertKind::Tip;
  if (iequals(text, "[!IMPORTANT]")) return AlertKind::Important;
  if (iequals(text, "[!WARNING]")) return AlertKind::Warning;
  if (iequals(text, "[!CAUTION]")) return AlertKind::Caution;
  return AlertKind::None;
}

// Scanning position within the current line. `column` expands tabs to stops of four.
struct Cursor {
  std::string_view line;
  size_t offset = 0;
  size_t column = 0;
  size_t first_nonspace = 0;
  size_t first_nonspace_column = 0;
  size_t indent = 0;
  bool blank = false;
  bool partially_consumed_tab = false;

  void reset() {
    offset = column = first_nonspace = first_nonspace_column = indent = 0;
    blank = partially_consumed_tab = false;
  }

  char at(size_t index) const { return index < line.size() ? line[index] : '\0'; }

  void find_first_nonspace() {
    first_nonspace = offset;
    first_nonspace_column = column;
    partially_consumed_tab = false;
    while (first_nonspace < line.size()) {
      const char c = line[first_nonspace];
      if (c == ' ') {
        ++first_nonspace;
        ++first_nonspace_column;
      } else if (c == '\t') {
        ++first_nonspace;
        first_nonspace_column += kCodeIndent - (first_nonspace_column % kCodeIndent);
      } else {
        break;
      }
    }
    indent = first_nonspace_column - column;
    blank = first_nonspace >= line.size();
  }

  // Moves forward `count` bytes, or `count` columns when `columns` is set (a tab may
  // then end up only partly consumed, with `offset` left on it).
  void advance(size_t count, bool columns) {
    partially_consumed_tab = false;
    if (!columns) {
      offset += count;
      column += count;
      return;
    }
    while (count > 0 && offset < line.size()) {
      if (line[offset] == '\t') {
        const size_t to_tab = kCodeIndent - (column % kCodeIndent);
        if (to_tab > count) {
          column += count;
          partially_consumed_tab = true;
          return;
        }
        ++offset;
        column += to_tab;
        count -= to_tab;
      } else {
        ++offset;
        ++column;
        --count;
      }
    }
  }

  // Byte offset where remaining text starts; a partly consumed tab is skipped whole.
  size_t text_start() const { return offset + (partially_consumed_tab ? 1 : 0); }
};

struct ListMarker {
  ListKind kind = ListKind::Bullet;
  char marker = 0;
  uint32_t start = 1;
  size_t marker_length = 0;
  size_t padding = 0;
  size_t marker_column = 0;
  bool blank_rest = false;
};

// ---- Line shape recognisers, all applied from a first non-space character. ----------

int atx_level(std::string_view line, size_t at) {
  const size_t level = run_of(line, at, '#');
  if (level == 0 || level > 6) return 0;
  const size_t next = at + level;
  if (next < line.size() && !is_space_or_tab(line[next])) return 0;
  return static_cast<int>(level);
}

int setext_level(std::string_view line, size_t at) {
  const char c = at < line.size() ? line[at] : '\0';
  if (c != '=' && c != '-') return 0;
  const size_t length = run_of(line, at, c);
  return only_blanks(line, at + length) ? (c == '=' ? 1 : 2) : 0;
}

bool is_thematic_break(std::string_view line, size_t at) {
  const char c = at < line.size() ? line[at] : '\0';
  if (c != '*' && c != '-' && c != '_') return false;
  size_t count = 0;
  for (size_t i = at; i < line.size(); ++i) {
    if (line[i] == c) {
      ++count;
    } else if (!is_space_or_tab(line[i])) {
      return false;
    }
  }
  return count >= 3;
}

bool is_closing_fence(std::string_view line, size_t at, char fence_char, size_t opening_length) {
  const size_t length = run_of(line, at, fence_char);
  return at < line.size() && line[at] == fence_char && length >= opening_length && only_blanks(line, at + length);
}

bool is_delimiter_cell(std::string_view cell) {
  cell = trim(cell);
  size_t at = 0;
  if (at < cell.size() && cell[at] == ':') ++at;
  const size_t dashes = run_of(cell, at, '-');
  if (dashes == 0) return false;
  at += dashes;
  if (at < cell.size() && cell[at] == ':') ++at;
  return at == cell.size();
}

Align delimiter_alignment(std::string_view cell) {
  cell = trim(cell);
  const bool left = !cell.empty() && cell.front() == ':';
  const bool right = !cell.empty() && cell.back() == ':';
  if (left && right) return Align::Center;
  if (left) return Align::Left;
  if (right) return Align::Right;
  return Align::None;
}

// Splits a table row at the pipes that separate cells. Only a backslash protects a
// pipe, not even a code span. Surrounding pipes are dropped and each cell is trimmed.
void split_table_row(std::string_view line, size_t start, std::vector<TableCell>& cells) {
  cells.clear();
  size_t cell_start = start;
  while (cell_start < line.size() && is_space_or_tab(line[cell_start])) ++cell_start;
  size_t i = cell_start;
  while (i < line.size()) {
    const char c = line[i];
    if (c == '\\') {
      i += 2;
      continue;
    }
    if (c == '|') {
      cells.push_back(TableCell{static_cast<uint32_t>(cell_start), static_cast<uint32_t>(i), Align::None});
      cell_start = i + 1;
    }
    ++i;
  }
  cells.push_back(TableCell{static_cast<uint32_t>(cell_start), static_cast<uint32_t>(line.size()), Align::None});

  const auto is_blank_cell = [&](const TableCell& cell) { return trim(line.substr(cell.start, cell.end - cell.start)).empty(); };
  if (cells.size() > 1 && is_blank_cell(cells.front())) cells.erase(cells.begin());
  if (cells.size() > 1 && is_blank_cell(cells.back())) cells.pop_back();

  for (TableCell& cell : cells) {
    while (cell.start < cell.end && is_space_or_tab(line[cell.start])) ++cell.start;
    while (cell.end > cell.start && is_space_or_tab(line[cell.end - 1])) --cell.end;
  }
}

// True when the line is a table delimiter row; `alignments` receives the columns.
bool parse_delimiter_row(std::string_view line, size_t start, std::vector<Align>& alignments) {
  std::vector<TableCell> cells;
  split_table_row(line, start, cells);
  if (cells.empty()) return false;
  alignments.clear();
  for (const TableCell& cell : cells) {
    const std::string_view text = line.substr(cell.start, cell.end - cell.start);
    if (!is_delimiter_cell(text)) return false;
    alignments.push_back(delimiter_alignment(text));
  }
  return true;
}

// True when a line starts a block of its own and therefore ends an open table.
bool starts_other_block(std::string_view line, size_t at, size_t indent) {
  if (indent >= kCodeIndent) return true;
  const char c = at < line.size() ? line[at] : '\0';
  if (c == '>') return true;
  if (atx_level(line, at) > 0 || setext_level(line, at) > 0 || is_thematic_break(line, at)) return true;
  if ((c == '`' || c == '~') && run_of(line, at, c) >= 3) return true;
  if (html_block_start_type(line, at, true) > 0) return true;
  if (c == '-' || c == '+' || c == '*') {
    const char after = at + 1 < line.size() ? line[at + 1] : '\0';
    if (is_space_or_tab(after) || after == '\0') return true;
  } else if (is_digit(c)) {
    size_t digits = 0;
    while (at + digits < line.size() && is_digit(line[at + digits])) ++digits;
    const char delim = at + digits < line.size() ? line[at + digits] : '\0';
    if (digits <= 9 && (delim == '.' || delim == ')')) {
      const char after = at + digits + 1 < line.size() ? line[at + digits + 1] : '\0';
      if (is_space_or_tab(after) || after == '\0') return true;
    }
  }
  return false;
}

class BlockParser {
 public:
  BlockParser(Document& doc, const ParseOptions& options)
      : doc_(doc), options_(options), lines_(*doc.source) {
    doc_.root = doc_.create_block(BlockType::Document, nullptr);
    stack_.push_back(doc_.root);
  }

  void run() {
    // A terminator after the last text line does not start another line.
    size_t count = lines_.line_count();
    if (count > 1 && lines_.line(count - 1).empty()) --count;
    size_t first = 0;
    if (options_.front_matter) first = parse_front_matter();
    for (line_number_ = first; line_number_ < count; ++line_number_) process_line();
    while (stack_.size() > 1) close_tip();
  }

 private:
  // ---- Small helpers ----

  char at(size_t index) const { return cur_.at(index); }

  // A block and everything above it now reach to the end of the current line.
  void touch(Block* block) {
    for (Block* b = block; b; b = b->parent) b->line_end = line_number_ + 1;
  }

  // Creates a block as the last child of `parent` and makes it the innermost open block.
  Block* add_child(Block* parent, BlockType type) {
    Block* block = doc_.create_block(type, parent);
    block->line_start = line_number_;
    stack_.push_back(block);
    touch(block);
    return block;
  }

  // Appends the rest of the current line as a content line starting at byte `column`.
  // `leading_spaces` are virtual spaces that precede it (see Block::content_leading_spaces).
  void add_content_line(Block* leaf, size_t column, uint32_t leading_spaces = 0) {
    const uint32_t packed = Block::pack_column(static_cast<uint32_t>(column), leading_spaces);
    if (leaf->content_line_count == 0) {
      leaf->content_line_start = line_number_;
      leaf->prefix = packed;
    } else if (leaf->content_line_count == 1) {
      leaf->prefixes = {leaf->prefix, packed};
    } else {
      leaf->prefixes.push_back(packed);
    }
    ++leaf->content_line_count;
    const size_t length = cur_.line.size() > column ? cur_.line.size() - column : 0;
    leaf->content_length += leading_spaces + length + (leaf->content_line_count > 1 ? 1 : 0);
    touch(leaf);
  }

  // Drops blank lines from the end of an indented code block.
  void trim_trailing_blank_lines(Block* leaf) {
    while (leaf->content_line_count > 0) {
      const size_t index = leaf->content_line_count - 1;
      const std::string_view raw = lines_.line(leaf->content_line_start + index);
      if (!trim(raw).empty()) break;
      --leaf->content_line_count;
      leaf->line_end = leaf->content_line_start + leaf->content_line_count;
    }
  }

  static bool ends_with_blank_line(const Block* block) {
    for (const Block* b = block; b; b = b->last_child) {
      if (b->last_line_blank) return true;
    }
    return false;
  }

  bool is_tight(const Block* list) const {
    for (const Block* item = list->first_child; item; item = item->next) {
      if (ends_with_blank_line(item) && item->next) return false;
      for (const Block* child = item->first_child; child; child = child->next) {
        if (ends_with_blank_line(child) && (item->next || child->next)) return false;
      }
    }
    return true;
  }

  // Pulls the link reference definitions off the start of a paragraph. What remains
  // is the paragraph's visible text (nothing at all for `defs_only`).
  void extract_definitions(Block* paragraph) {
    if (paragraph->defs_checked) return;
    paragraph->defs_checked = true;
    const std::string text = doc_.content(*paragraph);
    size_t pos = 0;
    size_t last_end = 0;
    std::string label;
    LinkDef def;
    for (;;) {
      const size_t next = parse_link_definition(text, pos, label, def);
      if (next == kNpos) break;
      doc_.link_defs.emplace(label, def);  // the first definition of a label wins
      last_end = next;
      pos = next;
      while (pos < text.size() && is_space_or_tab(text[pos])) ++pos;
      if (pos < text.size() && text[pos] == '\n') {
        ++pos;
        while (pos < text.size() && is_space_or_tab(text[pos])) ++pos;
      }
      if (pos >= text.size()) break;
    }
    paragraph->defs_end = static_cast<uint32_t>(last_end);
    paragraph->defs_only = last_end > 0 && trim(std::string_view(text).substr(last_end)).empty();
  }

  void finalize(Block* block) {
    switch (block->type) {
      case BlockType::Paragraph:
        extract_definitions(block);
        break;
      case BlockType::CodeBlock:
        if (!block->fenced) trim_trailing_blank_lines(block);
        break;
      case BlockType::List:
        block->tight = is_tight(block);
        break;
      default:
        break;
    }
  }

  void close_tip() {
    Block* block = stack_.back();
    stack_.pop_back();
    finalize(block);
  }

  // Closes the blocks that step 1 left unmatched.
  void close_unmatched(size_t matched) {
    while (stack_.size() > matched + 1) close_tip();
  }

  // Closes the unmatched blocks before the first new block is opened on this line. It
  // must never run again afterwards: the new blocks sit at the same stack positions.
  void close_before_opening(size_t matched) {
    if (unmatched_closed_) return;
    unmatched_closed_ = true;
    close_unmatched(matched);
  }

  // Prepares `container` for a new block: closes what step 1 left unmatched, and since
  // a paragraph cannot contain other blocks, a block starting in an open paragraph
  // becomes its sibling instead. Lists hold list items only, so any other block (and
  // paragraphs added by add_remaining_text) is attached above a list container.
  static Block* above_lists(Block* container) {
    while (container->type == BlockType::List) container = container->parent;
    return container;
  }

  void open_under(Block*& container, size_t matched, bool list_item = false) {
    close_before_opening(matched);
    if (container->type == BlockType::Paragraph && container == stack_.back()) {
      close_tip();
      container = container->parent;
    }
    if (list_item || container->type != BlockType::List) return;
    // The block goes next to the list, so the list ends here.
    container = above_lists(container);
    close_down_to(container);
  }

  // Finalizes every open block deeper than `target`, which stays open.
  void close_down_to(const Block* target) {
    while (stack_.size() > 1 && stack_.back() != target) close_tip();
  }

  // ---- Front matter ----

  size_t parse_front_matter() {
    if (lines_.line_count() == 0 || trim(lines_.line(0)) != "---") return 0;
    for (size_t closer = 1; closer < lines_.line_count(); ++closer) {
      const std::string_view text = trim(lines_.line(closer));
      if (text != "---" && text != "...") continue;
      Block* matter = add_child(doc_.root, BlockType::FrontMatter);
      matter->closed = true;
      matter->line_start = 0;
      matter->fence_indent = 0;
      for (size_t i = 1; i < closer; ++i) {
        if (matter->content_line_count == 0) matter->content_line_start = i;
        else if (matter->content_line_count == 1) matter->prefixes = {matter->prefix, 0};
        else matter->prefixes.push_back(0);
        ++matter->content_line_count;
        matter->content_length += lines_.line(i).size() + (matter->content_line_count > 1 ? 1 : 0);
      }
      matter->trim_end = 0;
      close_tip();
      matter->line_end = closer + 1;
      return closer + 1;
    }
    return 0;
  }

  // ---- Step 1: do the open blocks continue on this line? ----

  bool match_continuation(Block* block) {
    switch (block->type) {
      case BlockType::Blockquote: {
        cur_.find_first_nonspace();
        if (cur_.indent > 3 || at(cur_.first_nonspace) != '>') return false;
        const size_t marker = cur_.first_nonspace;
        cur_.advance(marker + 1 - cur_.offset, false);
        if (is_space_or_tab(at(cur_.offset))) cur_.advance(1, true);
        touch(block);
        return true;
      }
      case BlockType::ListItem:
      case BlockType::FootnoteDef: {
        // The content column counts from where the enclosing containers' markers end,
        // so it holds even when those markers get wider or narrower on this line.
        cur_.find_first_nonspace();
        if (cur_.indent >= block->content_column) {
          cur_.advance(block->content_column, true);
          return true;
        }
        return cur_.blank && block->first_child != nullptr;
      }
      case BlockType::CodeBlock:
        if (block->fenced) {
          cur_.find_first_nonspace();
          if (cur_.indent <= 3 &&
              is_closing_fence(cur_.line, cur_.first_nonspace, block->fence_char, block->fence_length)) {
            block->closed = true;
            touch(block);
            closer_ = block;
            return false;
          }
        } else {
          cur_.find_first_nonspace();
          if (cur_.indent >= kCodeIndent) {
            cur_.advance(kCodeIndent, true);
          } else if (!cur_.blank) {
            return false;
          }
        }
        return true;
      case BlockType::MathBlock: {
        cur_.find_first_nonspace();
        const size_t close = cur_.line.find("$$", cur_.first_nonspace);
        if (close == kNpos) return true;
        block->closed = true;
        // Only a line that carries text before the closer becomes a content line, so
        // only then is anything trimmed from the end.
        if (close > cur_.first_nonspace) {
          add_content_line(block, cur_.first_nonspace);
          block->trim_end = static_cast<uint32_t>(cur_.line.size() - close);
          block->content_length -= std::min<size_t>(block->trim_end, block->content_length);
        }
        touch(block);
        closer_ = block;
        return false;
      }
      case BlockType::HtmlBlock:
        if (!html_block_ends(block->html_type, cur_.line)) return true;
        if (block->html_type <= 5) {
          // The line with the closing string is still part of the block.
          cur_.find_first_nonspace();
          add_content_line(block, cur_.offset);
          closer_ = block;
        }
        return false;
      case BlockType::Paragraph:
        cur_.find_first_nonspace();
        return !cur_.blank;
      case BlockType::List:
        return true;
      default:
        return false;
    }
  }

  // A setext underline may close a paragraph that step 1 did not reach, provided the
  // only blocks in between are lists: the underline then belongs to the list item.
  bool setext_allowed_past_unmatched(size_t matched, const Block* paragraph) const {
    if (stack_[matched] == paragraph) return true;
    for (size_t i = matched + 1; i + 1 < stack_.size(); ++i) {
      const BlockType type = stack_[i]->type;
      if (type != BlockType::List && type != BlockType::ListItem) return false;
    }
    return stack_.back() == paragraph;
  }

  // ---- Step 2 pieces ----

  bool parse_list_marker(size_t at_marker, ListMarker& marker) const {
    const char c = at(at_marker);
    if (c == '\0') return false;
    size_t pos = at_marker;
    if (c == '-' || c == '+' || c == '*') {
      marker.kind = ListKind::Bullet;
      marker.marker = c;
      marker.marker_length = 1;
      pos = at_marker + 1;
    } else {
      uint32_t start = 0;
      size_t digits = 0;
      while (is_digit(at(pos))) {
        if (digits < 9) start = start * 10 + static_cast<uint32_t>(at(pos) - '0');
        ++digits;
        ++pos;
        if (digits > 9) return false;
      }
      const char delimiter = at(pos);
      if (digits == 0 || (delimiter != '.' && delimiter != ')')) return false;
      marker.kind = ListKind::Ordered;
      marker.marker = delimiter;
      marker.marker_length = digits + 1;
      marker.start = start;
      ++pos;
    }
    if (pos < cur_.line.size() && !is_space_or_tab(cur_.line[pos])) return false;

    // Whitespace between the marker and the content, measured in columns so that tabs
    // count with their full width.
    const size_t marker_end_column = cur_.first_nonspace_column + marker.marker_length;
    size_t column = marker_end_column;
    size_t probe = pos;
    while (is_space_or_tab(at(probe))) {
      column += at(probe) == '\t' ? kCodeIndent - column % kCodeIndent : 1;
      ++probe;
    }
    const size_t gap = column - marker_end_column;
    marker.blank_rest = probe >= cur_.line.size();
    marker.padding = (marker.blank_rest || gap > 4 || gap == 0) ? marker.marker_length + 1 : marker.marker_length + gap;
    marker.marker_column = cur_.first_nonspace_column;
    return true;
  }

  // Fills the heading converted from `paragraph` by the underline on the current line.
  void convert_setext_heading(Block* paragraph, int level) {
    paragraph->type = BlockType::Heading;
    paragraph->heading_level = static_cast<uint8_t>(level);
    paragraph->setext = true;
    touch(paragraph);
  }

  // Reads the ATX heading on the current line into a fresh block.
  void add_atx_heading(Block* container, size_t at_marker, int level) {
    Block* heading = add_child(container, BlockType::Heading);
    heading->heading_level = static_cast<uint8_t>(level);
    heading->marker_start = static_cast<uint32_t>(at_marker);
    heading->marker_end = static_cast<uint32_t>(at_marker + level);

    size_t start = at_marker + level;
    while (is_space_or_tab(at(start))) ++start;
    size_t end = cur_.line.size();
    while (end > start && is_space_or_tab(cur_.line[end - 1])) --end;
    size_t hashes = end;
    while (hashes > start && cur_.line[hashes - 1] == '#') --hashes;
    if (hashes < end && (hashes == start || is_space_or_tab(cur_.line[hashes - 1]))) {
      end = hashes;
      while (end > start && is_space_or_tab(cur_.line[end - 1])) --end;
    }
    heading->content_line_start = line_number_;
    heading->content_line_count = 1;
    heading->prefix = static_cast<uint32_t>(start);
    heading->trim_end = static_cast<uint32_t>(cur_.line.size() - end);
    heading->content_length = end - start;
  }

  // Leaves that cannot take another line.
  void close_finished_tip() {
    const Block* tip = stack_.back();
    if (tip->type == BlockType::Heading || tip->type == BlockType::ThematicBreak || tip->type == BlockType::Toc) {
      close_tip();
    }
  }

  // Fills `table` (already positioned at the header line) from the delimiter row on the
  // current line and consumes the body rows that follow.
  void build_table(Block* table, const std::vector<Align>& alignments) {
    const size_t columns = alignments.size();
    table->type = BlockType::Table;
    table->columns = static_cast<uint32_t>(columns);
    table->prefixes.clear();
    table->prefixes.shrink_to_fit();
    table->content_line_count = 0;
    table->content_length = 0;
    table->defs_end = 0;
    table->defs_only = false;

    std::vector<TableCell> cells;
    const Block* header_paragraph = table;
    const size_t header_column = header_paragraph->prefix;
    const size_t header_line = table->line_start;
    split_table_row(lines_.line(header_line), header_column, cells);

    TableRow header;
    header.start = static_cast<uint32_t>(header_column);
    header.end = static_cast<uint32_t>(lines_.line(header_line).size());
    for (size_t i = 0; i < columns; ++i) {
      TableCell cell = i < cells.size() ? cells[i] : TableCell{header.end, header.end, Align::None};
      cell.alignment = alignments[i];
      header.cells.push_back(cell);
    }
    table->rows.push_back(std::move(header));

    cur_.find_first_nonspace();
    TableRow delimiter;
    delimiter.delimiter = true;
    delimiter.start = static_cast<uint32_t>(cur_.first_nonspace);
    delimiter.end = static_cast<uint32_t>(cur_.line.size());
    split_table_row(cur_.line, cur_.first_nonspace, cells);
    for (size_t i = 0; i < columns; ++i) {
      delimiter.cells.push_back(i < cells.size() ? cells[i] : TableCell{delimiter.end, delimiter.end, Align::None});
    }
    table->rows.push_back(std::move(delimiter));

    const size_t count = lines_.line_count();
    while (line_number_ + 1 < count) {
      const std::string_view row_line = lines_.line(line_number_ + 1);
      Cursor probe;
      probe.line = row_line;
      probe.find_first_nonspace();
      if (probe.blank || starts_other_block(row_line, probe.first_nonspace, probe.indent)) break;
      ++line_number_;
      cur_.line = row_line;
      TableRow row;
      row.start = static_cast<uint32_t>(probe.first_nonspace);
      row.end = static_cast<uint32_t>(row_line.size());
      split_table_row(row_line, probe.first_nonspace, cells);
      for (size_t i = 0; i < columns; ++i) {
        row.cells.push_back(i < cells.size() ? cells[i] : TableCell{row.end, row.end, Align::None});
      }
      table->rows.push_back(std::move(row));
    }
    table->line_end = line_number_ + 1;
  }

  // Starts a paragraph, a [TOC] block or a block quote alert marker on the current
  // line. Returns the block that holds the line.
  Block* add_paragraph_like(Block* container) {
    cur_.find_first_nonspace();
    const size_t start = cur_.first_nonspace;
    const std::string_view text = cur_.line.substr(start);

    if (options_.toc && iequals(trim(text), "[toc]")) {
      Block* toc = add_child(container, BlockType::Toc);
      touch(toc);
      return toc;
    }
    if (options_.github_alerts && container->type == BlockType::Blockquote && container->first_child == nullptr) {
      const AlertKind kind = alert_kind(trim(text));
      if (kind != AlertKind::None) {
        container->alert = kind;
        container->alert_start = static_cast<uint32_t>(start);
        container->alert_end = static_cast<uint32_t>(cur_.line.size());
        container->alert_line = line_number_;
        touch(container);
        return container;
      }
    }
    Block* paragraph = add_child(container, BlockType::Paragraph);
    add_content_line(paragraph, start);
    return paragraph;
  }

  // ---- Step 3: the rest of the line is text ----

  // Appends the rest of the line to `container` and returns the block that took it.
  Block* add_remaining_text(Block* container) {
    // Step 1 or 2 may have stopped inside a tab; find_first_nonspace() clears that.
    const size_t start = cur_.text_start();
    const size_t cut_spaces = cur_.partially_consumed_tab ? kCodeIndent - cur_.column % kCodeIndent : 0;
    cur_.find_first_nonspace();
    switch (container->type) {
      case BlockType::Paragraph:
      case BlockType::MathBlock:
        add_content_line(container, cur_.first_nonspace);
        return container;
      case BlockType::CodeBlock:
        if (container->fenced) {
          // Up to as many spaces as indent the opening fence are not part of the content.
          cur_.advance(std::min<size_t>(container->fence_indent, cur_.indent), true);
          add_content_line(container, cur_.text_start(),
                           cur_.partially_consumed_tab ? kCodeIndent - cur_.column % kCodeIndent : 0);
        } else if (cur_.blank) {
          // A blank line still loses the code indentation; what is left of it is content.
          cur_.offset = 0;
          cur_.column = 0;
          cur_.advance(kCodeIndent, true);
          add_content_line(container, cur_.text_start(),
                           cur_.partially_consumed_tab ? kCodeIndent - cur_.column % kCodeIndent : 0);
        } else {
          // The columns consumed by the code indentation may end inside a tab; what is
          // left of that tab belongs to the content, as spaces.
          add_content_line(container, start, static_cast<uint32_t>(cut_spaces));
        }
        return container;
      case BlockType::HtmlBlock:
        add_content_line(container, start);
        return container;
      default:
        // A blank line leaves open lists open: they may simply continue after it.
        if (cur_.blank) return container;
        Block* above = above_lists(container);
        if (above != container) close_down_to(above);
        return add_paragraph_like(above);
    }
  }

  void after_line(Block* receiver) {
    // A blank line in these never separates anything: quote lines start with `>`, code
    // fences take the line as content, and an item without content yet has only begun.
    const bool exempt = receiver->type == BlockType::Blockquote || receiver->type == BlockType::Heading ||
                        (receiver->type == BlockType::CodeBlock && receiver->fenced) ||
                        (receiver->type == BlockType::ListItem && receiver->first_child == nullptr);
    if (cur_.blank && !exempt && receiver->last_child) receiver->last_child->last_line_blank = true;
    for (Block* b = receiver; b; b = b->parent) b->last_line_blank = false;
    close_finished_tip();
  }

  void process_line() {
    cur_.line = lines_.line(line_number_);
    cur_.reset();
    closer_ = nullptr;
    unmatched_closed_ = false;

    // Step 1.
    size_t matched = 0;
    while (matched + 1 < stack_.size() && match_continuation(stack_[matched + 1])) ++matched;
    const bool all_matched = matched + 1 == stack_.size();
    Block* const tip = stack_.back();

    if (closer_) {
      // The line closes a fenced code or math block and is nothing else.
      close_before_opening(matched);
      return;
    }

    // Step 2: new block starts.
    Block* container = stack_[matched];
    bool opened = false;
    bool finished = false;
    while (!finished) {
      // Code, HTML, math and footnote blocks take every following line as raw text.
      if (!container->is_container() && container->type != BlockType::Paragraph) break;
      // Absurd nesting is treated as text rather than allowed to grow without bound.
      if (stack_.size() >= kMaxNesting) break;
      cur_.find_first_nonspace();
      const size_t at_marker = cur_.first_nonspace;
      const bool indented = cur_.indent >= kCodeIndent;
      const char c = at(at_marker);
      // Column where the enclosing containers' content starts on this line.
      const size_t base_column = cur_.column;
      // A paragraph is open under the tip: it could continue lazily, so only block
      // starts allowed to interrupt a paragraph are recognised.
      const bool interrupts = !cur_.blank && stack_.back()->type == BlockType::Paragraph;
      Block* const paragraph = interrupts ? stack_.back() : nullptr;

      if (!indented && c == '>') {
        open_under(container, matched);
        cur_.advance(at_marker + 1 - cur_.offset, false);
        if (is_space_or_tab(at(cur_.offset))) cur_.advance(1, true);
        container = add_child(container, BlockType::Blockquote);
        opened = true;
        continue;
      }

      // A setext underline only applies when the paragraph itself was matched: across an
      // unmatched block quote or list item the line is lazy continuation text, or a
      // thematic break in its own right.
      if (!indented && paragraph == container) {
        const int level = setext_level(cur_.line, at_marker);
        if (level > 0) {
          // The definitions come out first: they are no heading text. A paragraph that
          // was nothing but definitions leaves the underline to be an ordinary line.
          extract_definitions(paragraph);
          if (!paragraph->defs_only) {
            convert_setext_heading(paragraph, level);
            finished = true;
            break;
          }
          close_tip();
          container = stack_.back();
          continue;
        }
      }

      if (!indented && paragraph == container && options_.gfm && paragraph->content_line_count == 1) {
        std::vector<Align> alignments;
        if (parse_delimiter_row(cur_.line, at_marker, alignments)) {
          std::vector<TableCell> header_cells;
          split_table_row(lines_.line(paragraph->content_line_start), paragraph->prefix, header_cells);
          if (header_cells.size() == alignments.size()) {
            build_table(paragraph, alignments);
            finished = true;
            break;
          }
        }
      }

      if (!indented && is_thematic_break(cur_.line, at_marker)) {
        open_under(container, matched);
        touch(add_child(container, BlockType::ThematicBreak));
        finished = true;
        break;
      }

      if (!indented) {
        const int level = atx_level(cur_.line, at_marker);
        if (level > 0) {
          open_under(container, matched);
          add_atx_heading(container, at_marker, level);
          finished = true;
          break;
        }
      }

      if (!indented) {
        const char fence = c;
        const size_t length = (fence == '`' || fence == '~') ? run_of(cur_.line, at_marker, fence) : 0;
        const bool backtick_in_info = fence == '`' && cur_.line.find('`', at_marker + length) != kNpos;
        if (length >= 3 && !backtick_in_info) {
          open_under(container, matched);
          Block* code = add_child(container, BlockType::CodeBlock);
          code->fenced = true;
          code->fence_char = fence;
          code->fence_length = static_cast<uint8_t>(length);
          // How far the fence sits inside the enclosing containers' content.
          code->fence_indent = static_cast<uint32_t>(cur_.first_nonspace_column - base_column);
          size_t info_start = at_marker + length;
          while (info_start < cur_.line.size() && is_space_or_tab(cur_.line[info_start])) ++info_start;
          size_t info_end = cur_.line.size();
          while (info_end > info_start && is_space_or_tab(cur_.line[info_end - 1])) --info_end;
          code->info_start = static_cast<uint32_t>(info_start);
          code->info_end = static_cast<uint32_t>(info_end);
          finished = true;
          break;
        }
      }

      if (!indented) {
        const int html_type = html_block_start_type(cur_.line, at_marker, !interrupts);
        if (html_type > 0) {
          open_under(container, matched);
          Block* html = add_child(container, BlockType::HtmlBlock);
          html->html_type = static_cast<uint8_t>(html_type);
          cur_.find_first_nonspace();
          add_content_line(html, cur_.offset);
          if (html_type <= 5 && html_block_ends(html_type, cur_.line)) close_tip();
          finished = true;
          break;
        }
      }

      if (!indented && options_.math && c == '$' && at(at_marker + 1) == '$') {
        open_under(container, matched);
        Block* math = add_child(container, BlockType::MathBlock);
        math->fence_indent = static_cast<uint32_t>(at_marker);
        const size_t close = cur_.line.find("$$", at_marker + 2);
        if (close != kNpos) {
          math->content_line_start = line_number_;
          math->content_line_count = 1;
          math->prefix = static_cast<uint32_t>(at_marker + 2);
          math->trim_end = static_cast<uint32_t>(cur_.line.size() - close);
          math->content_length = close - (at_marker + 2);
          math->closed = true;
          close_tip();
        } else if (at_marker + 2 < cur_.line.size()) {
          add_content_line(math, at_marker + 2);
        }
        finished = true;
        break;
      }

      // Like a link reference definition, a footnote definition ends an open paragraph.
      if (!indented && options_.footnotes && c == '[' && at(at_marker + 1) == '^') {
        size_t label_end = at_marker + 2;
        while (label_end < cur_.line.size() && cur_.line[label_end] != ']' && !is_space_or_tab(cur_.line[label_end]) &&
               cur_.line[label_end] != '[') {
          ++label_end;
        }
        if (label_end > at_marker + 2 && at(label_end) == ']' && at(label_end + 1) == ':') {
          open_under(container, matched);
          Block* def = add_child(container, BlockType::FootnoteDef);
          def->marker_start = static_cast<uint32_t>(at_marker);
          def->marker_end = static_cast<uint32_t>(label_end + 2);
          def->label_start = static_cast<uint32_t>(at_marker + 2);
          def->label_end = static_cast<uint32_t>(label_end);
          size_t content = label_end + 2;
          while (is_space_or_tab(at(content))) ++content;
          cur_.advance(content - cur_.offset, false);
          // The note's blocks follow like a list item's. Its continuation lines are
          // indented by four columns from the enclosing containers' content, however
          // long the label is.
          def->content_column = static_cast<uint32_t>(std::min<size_t>(cur_.column - base_column, kCodeIndent));
          doc_.footnotes.push_back(def);
          // The rest of the line is the first block of the note.
          container = def;
          opened = true;
          continue;
        }
      }

      {
        ListMarker marker;
        if (!indented && parse_list_marker(at_marker, marker)) {
          // Only a paragraph the marker sits directly in is protected: it is interrupted
          // by nothing but a non-blank bullet item or an ordered item starting at 1.
          // A paragraph further down (an unmatched list item or block quote above it)
          // loses to any new item: continuing it lazily is the weaker claim.
          const bool direct = container == paragraph;
          const bool may_start = !direct || ((marker.kind == ListKind::Bullet || marker.start == 1) && !marker.blank_rest);
          if (may_start) {
            open_under(container, matched, true);
            // Join the list that is already there when it uses the same marker; a new
            // marker kind starts a new list. An item that continues the list the walk
            // stopped at joins that list itself, not its last item.
            const auto same_kind = [&](const Block* list) {
              return list->type == BlockType::List && list->list_kind == marker.kind &&
                     list->list_marker == marker.marker;
            };
            Block* list = same_kind(container) ? container : nullptr;
            if (!list && container->last_child && same_kind(container->last_child)) list = container->last_child;
            if (!list) {
              list = add_child(container->type == BlockType::List ? container->parent : container, BlockType::List);
              list->list_kind = marker.kind;
              list->list_marker = marker.marker;
              list->start_number = marker.start;
            }
            Block* item = add_child(list, BlockType::ListItem);
            item->marker_start = static_cast<uint32_t>(at_marker);
            item->marker_end = static_cast<uint32_t>(at_marker + marker.marker_length);
            // Indentation of the content relative to the enclosing containers' content.
            item->content_column = static_cast<uint32_t>(marker.marker_column - base_column + marker.padding);
            container = item;
            opened = true;

            cur_.advance(marker.marker_column + marker.padding - cur_.column, true);
            if (marker.blank_rest) {
              // Nothing follows the marker on this line. The item stays open: content on
              // the very next line belongs to it, while a blank line ends it empty.
              cur_.column += cur_.line.size() - cur_.offset;
              cur_.offset = cur_.line.size();
              break;
            }
            cur_.find_first_nonspace();
            if (options_.gfm && at(cur_.first_nonspace) == '[') {
              const char state = ascii_lower(at(cur_.first_nonspace + 1));
              const char next = at(cur_.first_nonspace + 2);
              const char after = at(cur_.first_nonspace + 3);
              if ((state == ' ' || state == 'x') && next == ']' && (is_space_or_tab(after) || after == '\0')) {
                item->checkbox = state == 'x' ? CheckboxState::Checked : CheckboxState::Unchecked;
                item->checkbox_start = static_cast<uint32_t>(cur_.first_nonspace);
                item->checkbox_end = static_cast<uint32_t>(cur_.first_nonspace + 3);
                cur_.advance(cur_.first_nonspace + 3 - cur_.offset, false);
                if (is_space_or_tab(at(cur_.offset))) cur_.advance(1, true);
              }
            }
            continue;
          }
        }
      }

      if (indented && !interrupts && !cur_.blank) {
        open_under(container, matched);
        container = add_child(container, BlockType::CodeBlock);
        cur_.advance(kCodeIndent, true);
        opened = true;
      }
      break;
    }

    Block* receiver = container;
    if (!finished) {
      Block* target = container;
      if (!opened && !all_matched && !cur_.blank && tip->type == BlockType::Paragraph) {
        // Lazy continuation: the line belongs to the open paragraph instead.
        target = tip;
      } else {
        close_before_opening(matched);
      }
      receiver = add_remaining_text(target);
    }
    after_line(receiver);
  }

  Document& doc_;
  const ParseOptions& options_;
  const LineSource& lines_;
  std::vector<Block*> stack_;
  Cursor cur_;
  size_t line_number_ = 0;
  Block* closer_ = nullptr;
  bool unmatched_closed_ = false;
};

}  // namespace

void parse_blocks(Document& doc, const ParseOptions& options) {
  BlockParser(doc, options).run();
}

}  // namespace zmora::md
