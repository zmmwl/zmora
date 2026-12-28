#include "editor.h"

#include <algorithm>

#include "utf8.h"

namespace zmora {

namespace {

bool is_blank(std::string_view line) {
  for (const char c : line) {
    if (c != ' ' && c != '\t') return false;
  }
  return true;
}

bool shows_inline_text(RowKind kind) { return kind == RowKind::Paragraph || kind == RowKind::Heading; }
bool shows_raw_text(RowKind kind) {
  return kind == RowKind::Code || kind == RowKind::Math || kind == RowKind::Html || kind == RowKind::FrontMatter;
}
bool is_single_position(RowKind kind) {
  return kind == RowKind::Empty || kind == RowKind::EmptyItem || kind == RowKind::EmptyQuote;
}
bool can_join(RowKind kind) {
  return shows_inline_text(kind) || kind == RowKind::EmptyItem || kind == RowKind::EmptyQuote || kind == RowKind::Empty;
}

BlockView empty_view() {
  BlockView view;
  view.offsets.push_back(0);
  return view;
}

BlockView identity_view(std::string text) {
  BlockView view;
  const uint32_t size = static_cast<uint32_t>(text.size());
  for (uint32_t i = 0; i < size; i += static_cast<uint32_t>(utf8_seq_len(static_cast<unsigned char>(text[i])))) {
    view.offsets.push_back(i);
  }
  view.offsets.push_back(size);
  if (size > 0) view.runs.push_back(ViewRun{0, size, 0, kNone});
  view.text = std::move(text);
  return view;
}

// Classes for word movement: whitespace, a run of letters and digits, one character of
// a script that does not put spaces between words, and everything else.
int char_class(uint32_t cp) {
  if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r') return 0;
  if (cp < 0x80) return is_ascii_alnum(static_cast<char>(cp)) || cp == '_' ? 1 : 3;
  const bool unspaced = (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) ||
                        (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF66 && cp <= 0xFF9D);
  return unspaced ? 2 : 1;
}

uint32_t char_at(std::string_view text, size_t at) {
  size_t length = 0;
  return utf8_decode(text.substr(at), length);
}

// Where the next word to the right begins, or the end of the text.
size_t next_word(std::string_view text, size_t at) {
  const size_t size = text.size();
  while (at < size && char_class(char_at(text, at)) == 0) at = utf8_next(text, at);
  if (at >= size) return size;
  const int kind = char_class(char_at(text, at));
  at = utf8_next(text, at);
  if (kind == 2) return at;
  while (at < size && char_class(char_at(text, at)) == kind) at = utf8_next(text, at);
  return at;
}

// Where the word to the left begins, or the start of the text.
size_t previous_word(std::string_view text, size_t at) {
  while (at > 0) {
    const size_t before = utf8_prev(text, at);
    if (char_class(char_at(text, before)) != 0) break;
    at = before;
  }
  if (at == 0) return 0;
  const int kind = char_class(char_at(text, utf8_prev(text, at)));
  at = utf8_prev(text, at);
  if (kind == 2) return at;
  while (at > 0 && char_class(char_at(text, utf8_prev(text, at))) == kind) at = utf8_prev(text, at);
  return at;
}

// Byte offset of the character with index `index`. The view counts characters; the
// word scanners, bytes.
size_t char_to_byte(std::string_view text, size_t index) {
  size_t at = 0;
  while (index-- > 0 && at < text.size()) at += utf8_seq_len(static_cast<unsigned char>(text[at]));
  return at;
}

// Content offset of the next word boundary left or right of `content` in what the row
// shows.
uint32_t word_boundary(const BlockView& view, uint32_t content, bool forward) {
  const std::string_view text = view.text;
  size_t index = view.to_display(content);
  size_t at = char_to_byte(text, index);
  const size_t to = forward ? next_word(text, at) : previous_word(text, at);
  while (at < to) {
    at += utf8_seq_len(static_cast<unsigned char>(text[at]));
    ++index;
  }
  while (to < at) {
    at = utf8_prev(text, at);
    --index;
  }
  return view.to_content(index);
}

}  // namespace

EditorModel::EditorModel() : buffer_(), doc_(buffer_) { changed(TextPos()); }

void EditorModel::load(std::string_view text) {
  buffer_.load(text);
  changed(TextPos());
}

bool EditorModel::holds_caret(const Row& row) {
  return row.kind != RowKind::Table && row.kind != RowKind::Toc && row.kind != RowKind::Rule;
}

EditorModel::Place EditorModel::place() const {
  Place p;
  p.row = &doc_.rows()[caret_row_];
  if (!holds_caret(*p.row) || is_single_position(p.row->kind)) return p;
  p.block = p.row->block;
  p.content = static_cast<uint32_t>(std::min(doc_.parse().content_offset(*p.block, caret_), p.block->content_length));
  return p;
}

// Source position of content offset `content` of the row's text. A fence that has no
// line of its own yet has its one position at the end of the fence.
TextPos EditorModel::content_source(const Row& row, size_t content) const {
  if (row.block->content_line_count == 0) {
    const size_t line = std::min(row.block->line_start, buffer_.line_count() - 1);
    return TextPos(line, buffer_.line(line).size());
  }
  return doc_.parse().content_pos(*row.block, std::min<size_t>(content, row.block->content_length));
}

BlockView EditorModel::build_view(const Row& row, uint32_t focus) const {
  if (!row.block) return empty_view();
  if (shows_inline_text(row.kind)) {
    const std::string text = doc_.parse().content(*row.block);
    return make_block_view(text, row.block->inlines, row.block->inline_root, 0, static_cast<uint32_t>(text.size()), focus);
  }
  if (!shows_raw_text(row.kind)) return empty_view();
  return identity_view(doc_.parse().content(*row.block));
}

const BlockView& EditorModel::view(size_t row) const {
  if (views_.size() != doc_.rows().size()) {
    views_.assign(doc_.rows().size(), BlockView());
    view_built_.assign(doc_.rows().size(), 0);
  }
  if (!view_built_[row]) {
    views_[row] = build_view(doc_.rows()[row], kNone);
    view_built_[row] = 1;
  }
  return views_[row];
}

const BlockView& EditorModel::active_view() const {
  if (!active_built_) {
    const Place p = place();
    active_ = p.block ? build_view(*p.row, p.content) : view(caret_row_);
    active_built_ = true;
  }
  return active_;
}

TextPos EditorModel::position_at(size_t row, size_t display) const {
  const Row& r = doc_.rows()[row];
  if (!r.block || is_single_position(r.kind)) return doc_.start_of(r);
  return content_source(r, view(row).to_content(display));
}

TextPos EditorModel::row_start(size_t row) const {
  const Row& r = doc_.rows()[row];
  if (!r.block || is_single_position(r.kind)) return doc_.start_of(r);
  return content_source(r, 0);
}

TextPos EditorModel::row_end(size_t row) const {
  const Row& r = doc_.rows()[row];
  if (!r.block || is_single_position(r.kind)) return doc_.start_of(r);
  return content_source(r, r.block->content_length);
}

size_t EditorModel::caret_row_at_line(size_t line) const {
  const std::vector<Row>& rows = doc_.rows();
  const size_t from = doc_.row_at_line(line);
  for (size_t at = from; at < rows.size(); ++at) {
    if (holds_caret(rows[at])) return at;
  }
  for (size_t at = from; at-- > 0;) {
    if (holds_caret(rows[at])) return at;
  }
  return from;
}

void EditorModel::changed(TextPos caret) {
  doc_.refresh();
  views_.clear();
  view_built_.clear();
  active_built_ = false;
  caret_ = anchor_ = buffer_.clamp(caret);
  caret_row_ = caret_row_at_line(caret_.line);
  // A fence that has no line of its own yet has its one position at the end of it.
  const Row& row = doc_.rows()[caret_row_];
  if (row.block && row.block->content_line_count == 0 && !is_single_position(row.kind)) {
    caret_ = anchor_ = content_source(row, 0);
  }
}

void EditorModel::set_caret(TextPos pos) { put(pos, false, true); }

void EditorModel::move_to(TextPos pos, bool extend) { put(pos, extend, true); }

void EditorModel::set_selection(TextPos anchor, TextPos caret) {
  anchor_ = snapped(anchor);
  put(caret, true, true);
}

void EditorModel::place_caret(size_t row, size_t display, bool extend) {
  const std::vector<Row>& rows = doc_.rows();
  while (row < rows.size() && !holds_caret(rows[row])) ++row;
  // The document always ends with a row that holds the caret, so `row` is one by now.
  const Row& r = rows[row];
  // The row the caret leaves may be showing syntax it hides otherwise.
  const BlockView& shown = row == caret_row_ ? active_view() : view(row);
  caret_ = r.block && !is_single_position(r.kind) ? content_source(r, shown.to_content(display)) : doc_.start_of(r);
  caret_row_ = row;
  if (!extend) anchor_ = caret_;
  active_built_ = false;
  buffer_.close_undo_step();
}

// `pos` on the nearest position a row can hold: not inside syntax the row hides and
// not inside a character. A row with one position has it whatever comes in.
TextPos EditorModel::snapped(TextPos pos) const {
  pos = buffer_.clamp(pos);
  const Row& r = doc_.rows()[caret_row_at_line(pos.line)];
  if (is_single_position(r.kind)) return doc_.start_of(r);
  if (!r.block) return pos;
  const size_t content = std::min(doc_.parse().content_offset(*r.block, pos), r.block->content_length);
  // The row the caret is in shows what it hides otherwise: what is shown is where the caret can go.
  const size_t index = caret_row_at_line(pos.line);
  const BlockView& shown = index == caret_row_ ? active_view() : view(index);
  return content_source(r, shown.to_content(shown.to_display(static_cast<uint32_t>(content))));
}

// `snap`: the position comes from outside (a click, another row). Without it the
// position is one the row itself offered.
void EditorModel::put(TextPos pos, bool extend, bool snap) {
  pos = snap ? snapped(pos) : buffer_.clamp(pos);
  caret_ = pos;
  caret_row_ = caret_row_at_line(pos.line);
  if (!extend) anchor_ = pos;
  active_built_ = false;
  buffer_.close_undo_step();
}

void EditorModel::edit(TextPos from, TextPos to, std::string_view text, TextPos caret) {
  buffer_.replace(from, to, text);
  changed(caret);
}

void EditorModel::delete_selection() {
  const bool down = anchor_ < caret_;
  edit(down ? anchor_ : caret_, down ? caret_ : anchor_, std::string_view(), down ? anchor_ : caret_);
}

void EditorModel::insert_at_caret(std::string_view text) {
  const Place p = place();
  TextPos at = caret_;
  std::string all(text);
  if (!p.block) {
    // An empty paragraph or container: its one position. Past the end of the text the
    // paragraph does not exist yet and is separated from the block above first. An
    // empty paragraph with a block right below it makes the gap below as it is typed into.
    at = doc_.start_of(*p.row);
    all.insert(0, doc_.separator_before(*p.row));
    const Row& row = *p.row;
    if (row.kind == RowKind::Empty && !row.virtual_end && !row.quote_line && row.line + 1 < buffer_.line_count() &&
        !is_blank(buffer_.line(row.line + 1))) {
      all += '\n';
    }
  } else if (p.block->content_line_count == 0) {
    // An opened fence without a line of its own yet.
    all.insert(0, "\n");
  }
  edit(at, at, all, TextBuffer::advance(at, all));
}

void EditorModel::insert_text(std::string_view text) {
  if (text.empty()) return;
  buffer_.begin_edit_group();
  if (has_selection()) delete_selection();
  size_t start = 0;
  for (;;) {
    const size_t newline = text.find('\n', start);
    const std::string_view piece = text.substr(start, newline == std::string_view::npos ? newline : newline - start);
    if (!piece.empty()) insert_at_caret(piece);
    if (newline == std::string_view::npos) break;
    enter();
    start = newline + 1;
  }
  buffer_.end_edit_group();
}

// Takes the marker of an empty list item or block quote away; what is left of the line
// is what surrounds it.
void EditorModel::leave_container(const Row& row) {
  const size_t line = row.block->line_start;
  const std::string_view text = buffer_.line(line);
  size_t from = row.block->marker_start;
  if (row.kind == RowKind::EmptyQuote) {
    from = 0;
    while (from < text.size() && (text[from] == ' ' || text[from] == '\t')) ++from;
  }
  const TextPos at(line, std::min(from, text.size()));
  edit(at, TextPos(line, text.size()), std::string_view(), at);
}

// Leaves a block quote from its empty last paragraph: that paragraph and the blank
// line that separates it from the quote's text go, and the text ends there.
void EditorModel::leave_quote(const Row& row) {
  const size_t line = std::min(row.line, buffer_.line_count() - 1);
  const TextPos at(line > 0 ? line - 1 : line, 0);
  edit(at, TextPos(line, buffer_.line(line).size()), std::string_view(), at);
}

// What a new line inside the row's containers begins with: the quotes and the items
// around it. The innermost list item is continued as a new item; the ones around it
// only by their indentation.
std::string EditorModel::container_prefix(const Row& row) const {
  std::vector<const Block*> chain;  // innermost first, lists left out
  for (const Block* b = row.block->parent; b && b->type != BlockType::Document; b = b->parent) {
    if (b->type != BlockType::List) chain.push_back(b);
  }
  std::string prefix;
  size_t cursor = 0;  // column where the content of the container written last begins
  for (size_t i = chain.size(); i-- > 0;) {
    const Block& b = *chain[i];
    const size_t written = prefix.size();
    if (b.type == BlockType::Blockquote) {
      prefix.append(cursor - std::min(written, cursor), ' ');
      prefix += "> ";
      cursor = prefix.size();
      continue;
    }
    const size_t content = cursor + b.content_column;
    if (b.type == BlockType::ListItem && i == 0) {
      const Block* list = b.parent;
      std::string marker = list->list_kind == ListKind::Ordered ? std::to_string(row.number + 1) + list->list_marker
                                                                 : std::string(1, list->list_marker);
      marker += ' ';
      prefix.append(content - std::min(content, marker.size() + written), ' ');
      prefix += marker;
    }
    if (prefix.size() < content) prefix.append(content - prefix.size(), ' ');
    cursor = content;
  }
  return prefix;
}

void EditorModel::enter() {
  buffer_.begin_edit_group();
  if (has_selection()) delete_selection();
  const Place p = place();
  const Row& row = *p.row;
  if (!p.block) {
    if (row.kind == RowKind::EmptyItem || row.kind == RowKind::EmptyQuote) {
      leave_container(row);
    } else if (row.quote_line) {
      leave_quote(row);
    } else if (row.virtual_end) {
      // Past the end of the text: what separates the paragraph from the block above
      // is all it takes for the paragraph to be there, at the end of the text.
      const TextPos at = doc_.start_of(row);
      std::string text = doc_.separator_before(row);
      if (text.empty()) text = "\n";
      const size_t added = static_cast<size_t>(std::count(text.begin(), text.end(), '\n'));
      edit(at, at, text, TextPos(buffer_.line_count() + added - 1, 0));
    } else {
      // An empty paragraph: another one follows it.
      const TextPos at(std::min(row.line, buffer_.line_count() - 1), 0);
      edit(at, at, "\n", TextPos(at.line + 1, 0));
    }
    buffer_.end_edit_group();
    return;
  }
  if (!holds_caret(row)) {
    buffer_.end_edit_group();
    return;
  }

  // Whether the source line after the block's last one can carry the new paragraph.
  const auto followed_by_blank = [&](const Block& block) {
    return block.line_end >= buffer_.line_count() || is_blank(buffer_.line(block.line_end));
  };
  // A paragraph of its own after the block, at the end of its last line. The gap
  // before it is made unless one is there already; the caret is in the paragraph.
  const auto paragraph_after = [&](const Block& block) {
    const size_t last = std::min(block.line_end, buffer_.line_count()) - 1;
    const TextPos at(last, buffer_.line(last).size());
    edit(at, at, followed_by_blank(block) ? "\n" : "\n\n", TextPos(at.line + 2, 0));
  };
  const auto insert = [&](std::string text) {
    edit(caret_, caret_, text, TextBuffer::advance(caret_, text));
  };

  switch (row.kind) {
    case RowKind::Paragraph:
      if (row.quote) {
        // A new paragraph inside the quote: a blank line of its markers, then the line.
        const std::string prefix = container_prefix(row);
        insert("\n" + prefix.substr(0, prefix.find_last_of('>') + 1) + "\n" + prefix);
      } else if (row.item) {
        insert("\n" + container_prefix(row));  // the next item of the list
      } else if (row.footnote) {
        insert("\n\n" + container_prefix(row));  // a new paragraph of the note
      } else if (p.content == p.block->content_length) {
        paragraph_after(*p.block);
      } else {
        insert("\n\n");  // the rest of the text becomes a paragraph of its own
      }
      break;
    case RowKind::Heading:
      if (p.content == p.block->content_length) paragraph_after(*p.block);
      else insert("\n\n");  // the rest of the text leaves the heading
      break;
    case RowKind::Code:
    case RowKind::Math:
    case RowKind::Html:
    case RowKind::FrontMatter: {
      if (p.block->content_line_count == 0) {
        insert("\n");
        break;
      }
      const size_t first = p.block->content_line_start;
      const size_t index = std::min(caret_.line, first + p.block->content_line_count - 1) - first;
      const bool on_last_line = caret_.line + 1 >= first + p.block->content_line_count;
      // A block that ends at a blank line cannot hold an empty line, so a new paragraph
      // after it is what Enter asks for at its end.
      const bool holds_blank_lines = row.kind == RowKind::Code ? p.block->fenced : row.kind == RowKind::Math;
      if (on_last_line && !holds_blank_lines) {
        paragraph_after(*p.block);
        break;
      }
      // The new line begins like the one the caret is on.
      const std::string_view line = buffer_.line(caret_.line);
      std::string text = "\n";
      text.append(line.substr(0, std::min<size_t>(p.block->content_prefix(index), line.size())));
      text.append(p.block->content_leading_spaces(index), ' ');
      insert(std::move(text));
      break;
    }
    default:
      break;
  }
  buffer_.end_edit_group();
}

// Content offsets the caret can stand at in the row as shown now, and among them the
// ones that are inside a construct whose syntax is hidden. Where such a construct
// begins, the caret can stand just outside it (the offset its first marker starts at)
// or just inside it (where its text starts), which is one shown position but two.
void EditorModel::caret_stops(std::vector<uint32_t>& stops, std::vector<uint32_t>& inner) const {
  const BlockView& view = active_view();
  stops = view.offsets;
  for (const Concealed& concealed : view.concealed) {
    stops.push_back(concealed.start);
    inner.push_back(concealed.leading ? concealed.end : concealed.start);
    stops.push_back(inner.back());
  }
  const auto tidy = [](std::vector<uint32_t>& values) {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
  };
  tidy(stops);
  tidy(inner);
}

void EditorModel::go_to_row(size_t row, bool last, bool extend) {
  const std::vector<Row>& rows = doc_.rows();
  if (!last) {
    for (size_t at = row; at < rows.size(); ++at) {
      if (!holds_caret(rows[at])) continue;
      move_to(row_start(at), extend);
      return;
    }
    return;
  }
  if (row == 0) {
    move_to(row_start(0), extend);
    return;
  }
  for (size_t at = row; at-- > 0;) {
    if (!holds_caret(rows[at])) continue;
    move_to(row_end(at), extend);
    return;
  }
}

void EditorModel::move_left(bool extend) {
  const Place p = place();
  if (p.block) {
    std::vector<uint32_t> stops;
    std::vector<uint32_t> inner;
    caret_stops(stops, inner);
    const auto it = std::lower_bound(stops.begin(), stops.end(), p.content);
    if (it != stops.begin()) put(content_source(*p.row, *(it - 1)), extend, false);
    else go_to_row(caret_row_, true, extend);
  } else if (caret_row_ > 0) {
    go_to_row(caret_row_, true, extend);
  }
}

void EditorModel::move_right(bool extend) {
  const Place p = place();
  if (p.block) {
    std::vector<uint32_t> stops;
    std::vector<uint32_t> inner;
    caret_stops(stops, inner);
    const auto it = std::upper_bound(stops.begin(), stops.end(), p.content);
    if (it != stops.end()) put(content_source(*p.row, *it), extend, false);
    else go_to_row(caret_row_ + 1, false, extend);
  } else {
    go_to_row(caret_row_ + 1, false, extend);
  }
}

void EditorModel::move_home(bool extend) {
  const Place p = place();
  if (!p.block) return;
  put(content_source(*p.row, active_view().to_content(0)), extend, false);
}

void EditorModel::move_end(bool extend) {
  const Place p = place();
  if (!p.block) return;
  const BlockView& view = active_view();
  put(content_source(*p.row, view.to_content(view.text.size())), extend, false);
}

void EditorModel::move_word(bool forward, bool extend) {
  const Place p = place();
  if (!p.block) return;
  const uint32_t to = word_boundary(active_view(), p.content, forward);
  if (to == p.content) {
    if (forward) move_right(extend);
    else move_left(extend);
    return;
  }
  put(content_source(*p.row, to), extend, false);
}

void EditorModel::join_with_previous() {
  const std::vector<Row>& rows = doc_.rows();
  const Row& row = rows[caret_row_];
  const TextPos begin = row_start(caret_row_);
  size_t previous = caret_row_;
  while (previous > 0 && !can_join(rows[previous - 1].kind)) --previous;
  if (previous == 0) {
    // Nothing before to join: the markers on the line go instead, and what they marked
    // is plain text from there.
    const Block* marker = nullptr;
    if (row.item_start && row.item && row.item->line_start == caret_.line) marker = row.item;
    else if (row.footnote && row.footnote->line_start == caret_.line) marker = row.footnote;
    else if (row.kind == RowKind::Heading && !row.block->setext && row.block->line_start == caret_.line) marker = row.block;
    if (marker) {
      const TextPos at(caret_.line, marker->marker_start);
      edit(at, begin, std::string_view(), at);
    } else if (row.quote_start && row.block && row.block->line_start == caret_.line) {
      edit(TextPos(caret_.line, 0), begin, std::string_view(), TextPos(caret_.line, 0));
    } else if (row.kind == RowKind::Heading) {
      // A setext heading is made by the line under it.
      const size_t underline = row.block->line_start + row.block->content_line_count;
      edit(TextPos(underline - 1, buffer_.line(underline - 1).size()), TextPos(underline, buffer_.line(underline).size()),
           std::string_view(), caret_);
    }
    return;
  }
  --previous;
  const Row& before = rows[previous];
  // Into an empty paragraph the row moves up, so only what lies between the two is cut:
  // the paragraph's line break, and the markers that made the row what it was.
  const TextPos from = before.kind == RowKind::Empty ? TextPos(before.line, 0) : row_end(previous);
  if (from < begin) edit(from, begin, std::string_view(), from);
}

void EditorModel::join_next() {
  const std::vector<Row>& rows = doc_.rows();
  for (size_t at = caret_row_ + 1; at < rows.size(); ++at) {
    if (!can_join(rows[at].kind)) continue;
    if (rows[at].kind == RowKind::Empty) {
      // An empty paragraph goes alone; the caret stays with the row it is in.
      const TextRange range = empty_paragraph_range(rows[at]);
      edit(range.from, range.to, std::string_view(), caret_);
      return;
    }
    const TextPos to = row_start(at);
    const TextPos from = row_end(caret_row_);
    if (from < to) edit(from, to, std::string_view(), from);
    return;
  }
}

// One empty paragraph is one blank line. The last line of the text has no line break of
// its own to go with it: the one before does.
TextRange EditorModel::empty_paragraph_range(const Row& row) const {
  const size_t line = row.line;
  if (line + 1 < buffer_.line_count()) return TextRange{TextPos(line, 0), TextPos(line + 1, 0)};
  return TextRange{TextPos(line - 1, 0), TextPos(line, buffer_.line(line).size())};
}

// Takes the paragraph's line away. The caret goes where the paragraph joined to: the
// row above it on Backspace, the row below on Delete.
void EditorModel::remove_empty_paragraph(const Row& row, bool forwards) {
  if (buffer_.line_count() == 1) return;  // the only paragraph of an empty document
  const size_t line = row.line;
  const std::vector<Row>& rows = doc_.rows();
  size_t previous = caret_row_;
  while (previous > 0 && !holds_caret(rows[previous - 1])) --previous;
  size_t next = caret_row_ + 1;
  while (next < rows.size() && !holds_caret(rows[next])) ++next;
  TextPos caret;
  if (forwards || previous == 0) {
    if (next < rows.size()) {
      caret = row_start(next);
      // What follows a line that is taken away moves up into its place.
      if (caret.line > line) --caret.line;
    }
  } else {
    caret = row_end(previous - 1);
  }
  const TextRange range = empty_paragraph_range(row);
  edit(range.from, range.to, std::string_view(), caret);
}

void EditorModel::backspace() {
  buffer_.begin_edit_group();
  if (has_selection()) {
    delete_selection();
  } else {
    const Place p = place();
    const Row& row = *p.row;
    if (!p.block) {
      if (row.kind == RowKind::EmptyItem || row.kind == RowKind::EmptyQuote) {
        leave_container(row);
      } else if (row.kind == RowKind::Empty && row.quote_line) {
        leave_quote(row);
      } else if (row.kind == RowKind::Empty && !row.virtual_end) {
        remove_empty_paragraph(row, false);
      } else {
        // Past the end of the text there is nothing to take away: back to the end of what is there.
        for (size_t at = caret_row_; at-- > 0;) {
          if (!holds_caret(doc_.rows()[at])) continue;
          move_to(row_end(at), false);
          break;
        }
      }
    } else if (p.content > 0) {
      std::vector<uint32_t> stops;
      std::vector<uint32_t> inner;
      caret_stops(stops, inner);
      const auto it = std::lower_bound(stops.begin(), stops.end(), p.content);
      if (it != stops.begin()) {
        const uint32_t to = *(it - 1);
        if (std::binary_search(inner.begin(), inner.end(), to)) {
          // Just outside a construct: step in and show its syntax instead of deleting.
          put(content_source(row, to), false, false);
        } else {
          edit(content_source(row, to), caret_, std::string_view(), content_source(row, to));
        }
      }
    } else {
      join_with_previous();
    }
  }
  buffer_.end_edit_group();
}

void EditorModel::delete_forward() {
  buffer_.begin_edit_group();
  if (has_selection()) {
    delete_selection();
  } else {
    const Place p = place();
    const Row& row = *p.row;
    if (!p.block) {
      if (row.kind == RowKind::EmptyItem || row.kind == RowKind::EmptyQuote) {
        leave_container(row);
      } else if (row.kind == RowKind::Empty && row.quote_line) {
        leave_quote(row);
      } else if (row.kind == RowKind::Empty && !row.virtual_end) {
        remove_empty_paragraph(row, true);
      }
    } else if (p.content < p.block->content_length) {
      std::vector<uint32_t> stops;
      std::vector<uint32_t> inner;
      caret_stops(stops, inner);
      const auto it = std::upper_bound(stops.begin(), stops.end(), p.content);
      if (it != stops.end()) {
        if (std::binary_search(inner.begin(), inner.end(), *it)) put(content_source(row, *it), false, false);
        else edit(caret_, content_source(row, *it), std::string_view(), caret_);
      }
    } else if (p.block->content_line_count > 0) {
      join_next();
    }
  }
  buffer_.end_edit_group();
}

void EditorModel::delete_word(bool forward) {
  buffer_.begin_edit_group();
  if (has_selection()) {
    delete_selection();
  } else {
    const Place p = place();
    if (p.block) {
      const uint32_t to = word_boundary(active_view(), p.content, forward);
      if (to != p.content) {
        const TextPos target = content_source(*p.row, to);
        edit(forward ? caret_ : target, forward ? target : caret_, std::string_view(), forward ? caret_ : target);
      } else if (forward) {
        delete_forward();
      } else {
        backspace();
      }
    } else if (forward) {
      delete_forward();
    } else {
      backspace();
    }
  }
  buffer_.end_edit_group();
}

void EditorModel::select_word() {
  const Place p = place();
  if (!p.block) return;
  const BlockView& view = active_view();
  // Inside a run of one kind of text the run is the word. At the edge between two, it
  // is the one after the caret, which is what a click there landed on.
  const size_t at = char_to_byte(view.text, view.to_display(p.content));
  const int kind = at < view.text.size() ? char_class(char_at(view.text, at)) : 0;
  const int kind_before = at > 0 ? char_class(char_at(view.text, utf8_prev(view.text, at))) : -1;
  const bool inside = kind == kind_before && kind != 2;  // a script without spaces: every character a word
  const uint32_t before = kind == 0 || inside ? word_boundary(view, p.content, false) : p.content;
  const uint32_t after = word_boundary(view, p.content, true);
  if (before == after) return;
  anchor_ = content_source(*p.row, before);
  put(content_source(*p.row, after), true, false);
}

void EditorModel::select_row() {
  const TextPos start = row_start(caret_row_);
  const TextPos end = row_end(caret_row_);
  if (start == end) return;
  anchor_ = start;
  put(end, true, false);
}

void EditorModel::select_all() {
  const std::vector<Row>& rows = doc_.rows();
  size_t first = 0;
  while (first + 1 < rows.size() && !holds_caret(rows[first])) ++first;
  size_t last = rows.size() - 1;
  while (last > 0 && !holds_caret(rows[last])) --last;
  anchor_ = row_start(first);
  put(row_end(last), true, false);
}

void EditorModel::tab(bool backwards) {
  buffer_.begin_edit_group();
  if (has_selection()) delete_selection();
  const Place p = place();
  const Row& row = *p.row;
  if (row.item && row.item_start && row.item && row.block && row.item->line_start == row.block->line_start) {
    // Indent the item: the line gets wider before its marker.
    const size_t line = row.item->line_start;
    const std::string_view text = buffer_.line(line);
    size_t at = 0;
    while (at < text.size() && text[at] == '>') {
      ++at;
      if (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at;
    }
    if (backwards) {
      size_t remove = 0;
      if (at < text.size() && text[at] == '\t') remove = 1;
      while (remove < 2 && at + remove < text.size() && text[at + remove] == ' ') ++remove;
      if (remove > 0) {
        const TextPos pos(line, at);
        const size_t col = caret_.line == line && caret_.col >= at + remove ? caret_.col - remove : caret_.col;
        edit(pos, TextPos(line, at + remove), std::string_view(), TextPos(caret_.line, col));
      }
    } else {
      const TextPos pos(line, at);
      edit(pos, pos, "  ", caret_.line == line ? TextPos(line, caret_.col + 2) : caret_);
    }
  } else if (!backwards) {
    insert_at_caret("\t");
  }
  buffer_.end_edit_group();
}

void EditorModel::undo() {
  TextRange range;
  if (!buffer_.undo(&range)) return;
  changed(range.to);
}

void EditorModel::redo() {
  TextRange range;
  if (!buffer_.redo(&range)) return;
  changed(range.to);
}

}  // namespace zmora
