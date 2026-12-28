#include "text_buffer.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include "utf8.h"

namespace zmora {

namespace {

constexpr size_t kMaxUndoBytes = 64u * 1024 * 1024;
constexpr size_t kMaxUndoSteps = 20000;

// Returns `text` with every line terminator reduced to '\n'.
std::string normalize_newlines(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  size_t start = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '\r') continue;
    out.append(text.substr(start, i - start));
    out.push_back('\n');
    if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
    start = i + 1;
  }
  out.append(text.substr(start));
  return out;
}

size_t count_char(std::string_view s, char c) {
  size_t n = 0;
  for (char x : s) n += x == c;
  return n;
}

bool is_breaking(std::string_view s) {
  for (char c : s) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') return true;
  }
  return false;
}

}  // namespace

std::string_view eol_string(EolStyle eol) {
  switch (eol) {
    case EolStyle::CrLf:
      return std::string_view("\r\n");
    case EolStyle::Cr:
      return std::string_view("\r");
    default:
      return std::string_view("\n");
  }
}

void TextBuffer::rebuild_starts(size_t from_line) {
  const size_t n = lines_.size();
  starts_.resize(n + 1);
  size_t offset = starts_[from_line];
  for (size_t i = from_line; i < n; ++i) {
    starts_[i] = offset;
    offset += lines_[i].size() + 1;
  }
  starts_[n] = offset;
}

void TextBuffer::notify(size_t first_line, size_t lines_removed, size_t lines_added) {
  if (change_handler_) change_handler_(TextChange{first_line, lines_removed, lines_added});
}

void TextBuffer::load(std::string_view text) {
  const size_t old_lines = lines_.size();
  lines_.clear();

  size_t crlf = 0;
  size_t lf = 0;
  size_t cr = 0;
  size_t start = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    const size_t end = i;
    if (c == '\n') {
      ++lf;
    } else if (c == '\r') {
      if (i + 1 < text.size() && text[i + 1] == '\n') {
        ++crlf;
        ++i;
      } else {
        ++cr;
      }
    } else {
      continue;
    }
    lines_.emplace_back(text.substr(start, end - start));
    start = i + 1;
  }
  lines_.emplace_back(text.substr(start));

  // Keep whichever terminator the file mostly uses so saving does not rewrite the file.
  if (crlf + lf + cr > 0) {
    if (crlf >= lf && crlf >= cr) {
      eol_ = EolStyle::CrLf;
    } else if (cr > lf) {
      eol_ = EolStyle::Cr;
    } else {
      eol_ = EolStyle::Lf;
    }
  }

  rebuild_starts(0);
  undo_stack_.clear();
  undo_stack_.shrink_to_fit();
  redo_stack_.clear();
  redo_stack_.shrink_to_fit();
  undo_bytes_ = 0;
  group_depth_ = 0;
  group_has_step_ = false;
  last_step_unmergeable_ = true;
  base_id_ = 0;
  saved_id_ = 0;
  next_id_ = 0;
  ++revision_;
  notify(0, old_lines, lines_.size());
}

std::string TextBuffer::text() const {
  const std::string_view eol = eol_string(eol_);
  std::string out;
  out.reserve(length() + (lines_.size() - 1) * eol.size());
  for (size_t i = 0; i < lines_.size(); ++i) {
    if (i > 0) out.append(eol);
    out.append(lines_[i]);
  }
  return out;
}

size_t TextBuffer::offset_of(TextPos p) const {
  p = clamp(p);
  return starts_[p.line] + p.col;
}

TextPos TextBuffer::pos_at(size_t offset) const {
  const size_t n = lines_.size();
  if (offset >= starts_[n] - 1) return TextPos{n - 1, lines_[n - 1].size()};
  const size_t index =
      static_cast<size_t>(std::upper_bound(starts_.begin(), starts_.end(), offset) - starts_.begin());
  const size_t line = index - 1;
  return TextPos{line, offset - starts_[line]};
}

TextPos TextBuffer::clamp(TextPos p) const {
  if (p.line >= lines_.size()) return TextPos{lines_.size() - 1, lines_.back().size()};
  return TextPos{p.line, utf8_align(lines_[p.line], p.col)};
}

TextPos TextBuffer::prev_pos(TextPos p) const {
  p = clamp(p);
  if (p.col > 0) return TextPos{p.line, utf8_prev(lines_[p.line], p.col)};
  if (p.line == 0) return TextPos{0, 0};
  return TextPos{p.line - 1, lines_[p.line - 1].size()};
}

TextPos TextBuffer::next_pos(TextPos p) const {
  p = clamp(p);
  const std::string_view current = lines_[p.line];
  if (p.col < current.size()) return TextPos{p.line, utf8_next(current, p.col)};
  if (p.line + 1 < lines_.size()) return TextPos{p.line + 1, 0};
  return p;
}

TextPos TextBuffer::advance(TextPos pos, std::string_view text) {
  const size_t last_break = text.rfind('\n');
  if (last_break == std::string_view::npos) return TextPos{pos.line, pos.col + text.size()};
  return TextPos{pos.line + count_char(text, '\n'), text.size() - last_break - 1};
}

std::string TextBuffer::substring(TextPos from, TextPos to) const {
  if (to < from) std::swap(from, to);
  from = clamp(from);
  to = clamp(to);
  if (from.line == to.line) return std::string(lines_[from.line].substr(from.col, to.col - from.col));
  size_t size = lines_[from.line].size() - from.col + to.col + 1;
  for (size_t i = from.line + 1; i < to.line; ++i) size += lines_[i].size() + 1;
  std::string out;
  out.reserve(size);
  out.append(lines_[from.line].substr(from.col));
  for (size_t i = from.line + 1; i < to.line; ++i) {
    out.push_back('\n');
    out.append(lines_[i]);
  }
  out.push_back('\n');
  out.append(lines_[to.line].substr(0, to.col));
  return out;
}

void TextBuffer::apply(TextPos from, TextPos to, const std::string& text) {
  const size_t lines_removed = to.line - from.line + 1;
  const size_t lines_added = count_char(text, '\n') + 1;

  std::string joined = lines_[from.line].substr(0, from.col);
  joined += text;
  joined += lines_[to.line].substr(to.col);

  const auto first_slot = lines_.begin() + static_cast<std::ptrdiff_t>(from.line) + 1;
  if (to.line > from.line) lines_.erase(first_slot, first_slot + static_cast<std::ptrdiff_t>(to.line - from.line));

  const size_t first_break = joined.find('\n');
  if (first_break == std::string::npos) {
    lines_[from.line] = std::move(joined);
  } else {
    lines_[from.line].assign(joined, 0, first_break);
    std::vector<std::string> tail;
    size_t start = first_break + 1;
    for (size_t next = joined.find('\n', start);; next = joined.find('\n', start)) {
      if (next == std::string::npos) {
        tail.emplace_back(joined, start, std::string::npos);
        break;
      }
      tail.emplace_back(joined, start, next - start);
      start = next + 1;
    }
    lines_.insert(first_slot, std::make_move_iterator(tail.begin()), std::make_move_iterator(tail.end()));
  }

  rebuild_starts(from.line);
  notify(from.line, lines_removed, lines_added);
}

bool TextBuffer::merge_into_last(UndoStep& last, UndoStep& step) const {
  if (last.inserted.empty() && step.inserted.empty()) {
    // [Del] keeps removing at the same position, [Backspace] eats leftwards.
    if (step.pos == last.pos) {
      last.removed += step.removed;
      return true;
    }
    if (advance(step.pos, step.removed) == last.pos) {
      step.removed += last.removed;
      last.removed = std::move(step.removed);
      last.pos = step.pos;
      return true;
    }
    return false;
  }
  if (!last.removed.empty() || !step.removed.empty()) return false;
  // Typed characters join until a space or line break, so undo removes one word.
  if (step.pos != advance(last.pos, last.inserted)) return false;
  if (is_breaking(step.inserted)) return false;
  if (is_breaking(std::string_view(last.inserted).substr(last.inserted.size() - 1))) return false;
  last.inserted += step.inserted;
  return true;
}

void TextBuffer::trim_undo_memory() {
  while ((undo_bytes_ > kMaxUndoBytes || undo_stack_.size() > kMaxUndoSteps) && undo_stack_.size() > 1) {
    const UndoStep& oldest = undo_stack_.front();
    undo_bytes_ -= oldest.bytes();
    base_id_ = oldest.id;
    undo_stack_.pop_front();
    // The oldest surviving step must not look like the tail of a discarded group.
    undo_stack_.front().first_of_group = true;
  }
}

void TextBuffer::record(UndoStep step) {
  redo_stack_.clear();
  redo_stack_.shrink_to_fit();

  const size_t step_bytes = step.bytes();
  bool merged = false;
  if (!undo_stack_.empty()) {
    UndoStep& last = undo_stack_.back();
    const size_t before = last.bytes();
    if (group_depth_ > 0 ? group_has_step_ : !last_step_unmergeable_) {
      merged = merge_into_last(last, step);
      if (merged) {
        undo_bytes_ += last.bytes() - before;
        // The merged step produces a content state of its own, even though it reuses
        // the stack slot of the step it extended.
        last.id = ++next_id_;
      }
    }
  }
  if (!merged) {
    step.id = ++next_id_;
    step.first_of_group = !(group_depth_ > 0 && group_has_step_);
    undo_bytes_ += step_bytes;
    undo_stack_.push_back(std::move(step));
    trim_undo_memory();
  }
  group_has_step_ = group_depth_ > 0;
  last_step_unmergeable_ = group_depth_ > 0;
}

void TextBuffer::replace(TextPos from, TextPos to, std::string_view text) {
  if (to < from) std::swap(from, to);
  from = clamp(from);
  to = clamp(to);
  std::string inserted = normalize_newlines(text);
  if (from == to && inserted.empty()) return;
  UndoStep step{from, substring(from, to), std::move(inserted), true};
  apply(from, to, step.inserted);
  record(std::move(step));
  ++revision_;
}

void TextBuffer::begin_edit_group() {
  if (group_depth_ == 0) group_has_step_ = false;
  ++group_depth_;
}

void TextBuffer::end_edit_group() {
  if (group_depth_ > 0) --group_depth_;
  if (group_depth_ == 0) last_step_unmergeable_ = true;
}

void TextBuffer::close_undo_step() { last_step_unmergeable_ = true; }

bool TextBuffer::undo(TextRange* affected) {
  if (undo_stack_.empty()) return false;
  std::vector<UndoStep> group;
  do {
    group.push_back(std::move(undo_stack_.back()));
    undo_bytes_ -= group.back().bytes();
    undo_stack_.pop_back();
  } while (!group.back().first_of_group && !undo_stack_.empty());

  TextPos low = group.back().pos;
  TextPos high = group.back().pos;
  // Steps are undone newest first.
  for (auto it = group.rbegin(); it != group.rend(); ++it) {
    const TextPos end = advance(it->pos, it->inserted);
    apply(it->pos, end, it->removed);
    const TextPos restored_end = advance(it->pos, it->removed);
    if (it->pos < low) low = it->pos;
    if (high < restored_end) high = restored_end;
  }
  for (auto& step : group) redo_stack_.push_back(std::move(step));
  if (affected) {
    affected->from = low;
    affected->to = high;
  }
  ++revision_;
  close_undo_step();
  return true;
}

bool TextBuffer::redo(TextRange* affected) {
  if (redo_stack_.empty()) return false;
  std::vector<UndoStep> group;
  group.push_back(std::move(redo_stack_.back()));
  redo_stack_.pop_back();
  while (!redo_stack_.empty() && !redo_stack_.back().first_of_group) {
    group.push_back(std::move(redo_stack_.back()));
    redo_stack_.pop_back();
  }

  // The redo stack mirrors a group, so its reverse is the original order.
  TextPos low = group.back().pos;
  TextPos high = group.back().pos;
  for (auto it = group.rbegin(); it != group.rend(); ++it) {
    const TextPos end = advance(it->pos, it->removed);
    const size_t bytes = it->bytes();
    apply(it->pos, end, it->inserted);
    const TextPos inserted_end = advance(it->pos, it->inserted);
    if (it->pos < low) low = it->pos;
    if (high < inserted_end) high = inserted_end;
    undo_stack_.push_back(std::move(*it));
    undo_bytes_ += bytes;
  }
  trim_undo_memory();
  if (affected) {
    affected->from = low;
    affected->to = high;
  }
  ++revision_;
  close_undo_step();
  return true;
}

}  // namespace zmora
