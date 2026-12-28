#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "line_source.h"

namespace zmora {

// A position in the document: `col` is a UTF-8 byte offset inside the line and always
// sits on a character boundary. The end of a line (col == line length) is valid.
struct TextPos {
  size_t line = 0;
  size_t col = 0;

  TextPos() = default;
  TextPos(size_t l, size_t c) : line(l), col(c) {}
};

inline bool operator==(TextPos a, TextPos b) { return a.line == b.line && a.col == b.col; }
inline bool operator!=(TextPos a, TextPos b) { return !(a == b); }
inline bool operator<(TextPos a, TextPos b) { return a.line != b.line ? a.line < b.line : a.col < b.col; }
inline bool operator>(TextPos a, TextPos b) { return b < a; }
inline bool operator<=(TextPos a, TextPos b) { return !(b < a); }
inline bool operator>=(TextPos a, TextPos b) { return !(a < b); }

struct TextRange {
  TextPos from;
  TextPos to;
};

enum class EolStyle : unsigned char { Lf, CrLf, Cr };

// Line terminator used when the buffer is serialized.
std::string_view eol_string(EolStyle eol);

// Describes which lines a change touched, so listeners can reparse just that region.
struct TextChange {
  size_t first_line = 0;
  size_t lines_removed = 0;
  size_t lines_added = 0;
};

// Line-oriented UTF-8 text storage with grouped undo/redo.
// Line endings are normalized to '\n' internally; `eol_style` is what `text()` emits.
class TextBuffer : public LineSource {
 public:
  using ChangeHandler = std::function<void(const TextChange&)>;

  // Replaces the whole content. Line endings are detected from `text`; `eol_style` is
  // left untouched when `text` contains no line breaks at all.
  void load(std::string_view text);
  std::string text() const;

  size_t line_count() const override { return lines_.size(); }
  std::string_view line(size_t i) const override { return lines_[i]; }
  EolStyle eol_style() const { return eol_; }
  void set_eol_style(EolStyle eol) { eol_ = eol; }
  // Size in bytes of the LF-normalized content.
  size_t length() const { return starts_.back() - 1; }
  bool empty() const { return line_count() == 1 && line(0).empty(); }

  // Conversion between flat byte offsets (LF-normalized) and positions.
  size_t offset_of(TextPos p) const;
  // Maps an offset to a valid position; offsets inside a multi-byte character or at a
  // line terminator snap to the preceding boundary.
  TextPos pos_at(size_t offset) const;
  // Makes `p` a valid position: existing line, existing column, character boundary.
  TextPos clamp(TextPos p) const;

  TextPos prev_pos(TextPos p) const;
  TextPos next_pos(TextPos p) const;

  // Replaces [from, to] (order-insensitive) with `text`, which may contain '\n'.
  // '\r' in `text` is treated as a line terminator and normalized away.
  void replace(TextPos from, TextPos to, std::string_view text);
  void insert(TextPos p, std::string_view text) { replace(p, p, text); }
  void erase(TextPos from, TextPos to) { replace(from, to, std::string_view()); }
  std::string substring(TextPos from, TextPos to) const;

  // Edits made between begin/end are undone and redone as one step. Calls nest.
  void begin_edit_group();
  void end_edit_group();
  // Makes the previous edit unreachable for auto-merging, e.g. after the caret jumped.
  void close_undo_step();
  // `affected` receives the changed range after the operation.
  bool undo(TextRange* affected = nullptr);
  bool redo(TextRange* affected = nullptr);
  bool can_undo() const { return !undo_stack_.empty(); }
  bool can_redo() const { return !redo_stack_.empty(); }

  // Increments on every content change, including undo and redo. Never repeats.
  uint64_t revision() const { return revision_; }
  // Clean again once undo brings the content back to what was saved, unlike `revision`.
  // Also starts a new undo step, so undo never reaches past what was typed since.
  void mark_saved() {
    saved_id_ = state_id();
    last_step_unmergeable_ = true;
  }
  bool is_modified() const { return state_id() != saved_id_; }

  void set_change_handler(ChangeHandler handler) { change_handler_ = std::move(handler); }

  // End position of `text` if it were inserted at `pos`.
  static TextPos advance(TextPos pos, std::string_view text);

 private:
  struct UndoStep {
    TextPos pos;
    std::string removed;
    std::string inserted;
    // False for every edit after the first one inside an edit group.
    bool first_of_group = true;
    // Identity of the content state produced by this step.
    int64_t id = 0;
    size_t bytes() const { return removed.size() + inserted.size(); }
  };

  // Identity of the current content state; moving along the undo history moves between
  // the same identities again, which is what lets is_modified() become false after undo.
  int64_t state_id() const { return undo_stack_.empty() ? base_id_ : undo_stack_.back().id; }

  // Performs the splice without touching undo state.
  void apply(TextPos from, TextPos to, const std::string& text);
  void notify(size_t first_line, size_t lines_removed, size_t lines_added);
  void record(UndoStep step);
  // Folds `step` into the previous step when the two are one continuous gesture
  // (successive typed characters or deletions). Returns false if it cannot.
  bool merge_into_last(UndoStep& last, UndoStep& step) const;
  void trim_undo_memory();
  void rebuild_starts(size_t from_line);

  // Always holds at least one line: an empty document is one empty line.
  std::vector<std::string> lines_{std::string()};
  // starts_[i] is the flat offset of line i; the extra final entry is length() + 1,
  // as if the last line were followed by a terminator.
  std::vector<size_t> starts_{0, 1};
  EolStyle eol_ = EolStyle::Lf;
  uint64_t revision_ = 0;
  // State id before the oldest step still in the stack (it advances when old steps are
  // discarded), the state id that was last saved, and the last id handed out. Ids are
  // never reused, so a discarded redo branch can never alias the saved state.
  int64_t base_id_ = 0;
  int64_t saved_id_ = 0;
  int64_t next_id_ = 0;

  // Both stacks hold their steps in chronological order, oldest first.
  std::deque<UndoStep> undo_stack_;
  std::deque<UndoStep> redo_stack_;
  size_t undo_bytes_ = 0;
  size_t group_depth_ = 0;
  bool group_has_step_ = false;
  bool last_step_unmergeable_ = true;
  ChangeHandler change_handler_;
};

}  // namespace zmora
