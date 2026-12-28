#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <d2d1_1.h>
#include <dwrite.h>

#include "editor.h"
#include "gfx.h"
#include "theme.h"

namespace zmora {

// The page: lays the rows of a document out, draws them, and tells where pixels and
// positions of the text are the same thing. Everything it takes and gives is in DIPs
// from the top left of the page. The document reaches down from y = 0, and the scroll
// is how far down the top of the page is in the document.
class EditorView {
 public:
  EditorView(Graphics& gfx, EditorModel& model);

  void set_theme(const Theme& theme);
  // The page fills `width` x `height`. Every row is laid out anew: what was in view
  // stays in view.
  void set_bounds(float width, float height);
  // Every measurement is void: the drawing devices were made again.
  void forget_layouts();
  // What an input method is composing at the caret; empty when nothing is.
  void set_composition(std::wstring text);
  const std::wstring& composition() const { return composition_; }
  // Only the row the caret is in is drawn at full strength.
  void set_focus_mode(bool on) { focus_mode_ = on; }
  void set_caret_visible(bool visible) { caret_visible_ = visible; }
  // The caret, from the top of the document.
  D2D1_RECT_F caret_box();

  float width() const { return width_; }
  float height() const { return height_; }

  // Scrolling. A scroll has a place to get to, and frames bring it nearer.
  float scroll() const { return scroll_; }
  float scroll_goal() const { return scroll_goal_; }
  float max_scroll();
  // The row that is at `y` from the top of the page.
  size_t row_at_page(float y) {
    update_tops();
    return row_at(y + scroll_);
  }
  // The body type at `size`, for what is drawn around the text.
  IDWriteTextFormat* text_format(float size, bool trailing) {
    return format(false, size, DWRITE_FONT_WEIGHT_NORMAL, size * 1.35f, trailing);
  }
  // Scrolls to `y` from the top of the document, for whoever scrolls the page rather
  // than for the caret.
  void scroll_to(float y);
  // Brings the scroll nearer to where it is going; false once it is there.
  bool animate();
  // Scrolls by a page and puts the caret a page away from where it was: down the
  // document for a positive `direction`.
  void page(int direction, bool extend);
  // Brings the caret into view; `typewriter` keeps it in the middle of the page.
  void show_caret(bool typewriter);

  void draw(ID2D1DeviceContext* dc);

  // The mouse, at `x`, `y` from the top left of the page.
  void press(float x, float y, bool extend);
  void drag(float x, float y);
  void select_word();
  void select_row();
  // The caret a line up (negative) or down, as far across as it was before it moved.
  void move_vertical(int lines, bool extend);
  // A move that was not vertical ends a run of them: the next one starts from the caret.
  void reset_goal() { goal_x_ = -1.0f; }

  ID2D1SolidColorBrush* brush(D2D1_COLOR_F color);

 private:
  struct Layout {
    std::string text;              // the shown text the layout was made from
    std::wstring wide;             // the same for DirectWrite
    std::vector<uint32_t> units;   // UTF-16 offset of every character, and of the end
    std::vector<uint32_t> bytes;   // byte offset in `text` of every character
    struct Back {
      uint32_t start;
      uint32_t length;
      D2D1_COLOR_F color;
    };
    std::vector<Back> backs;       // what is drawn behind: inline code, highlights
    bool composing = false;
    ComPtr<IDWriteTextLayout> layout;
    float height = 0.0f;           // of the text
    float line_height = 0.0f;      // of one line of it
  };
  struct Table {
    std::string text;              // the source of the table, to tell a change apart
    std::vector<std::vector<ComPtr<IDWriteTextLayout>>> cells;  // row by row, the delimiter row left out
    std::vector<float> widths;     // of the columns
    std::vector<float> heights;    // of the rows
    float height = 0.0f;
  };
  struct Measure {
    size_t line = 0;
    RowKind kind = RowKind::Paragraph;
    size_t length = 0;             // of the block's text: tells a changed row from the same
    std::unique_ptr<Layout> layout;
    std::unique_ptr<Table> table;
    float height = 0.0f;           // of the whole row, its margin above included
    bool exact = false;            // measured, not estimated
  };
  struct Box {
    float x = 0;          // left of the text
    float width = 0;      // the text wraps at this width
    float top = 0;        // of the row, below its margin
    float text_top = 0;   // of its text
    float height = 0;     // margin, text and all
    float frame_left = 0;    // the box a block of code is on; `frame_width` is 0 without one
    float frame_width = 0;
    float frame_height = 0;
  };

  float padding() const;
  float margin() const;
  float content_width() const;

  void reconcile();
  void update_tops();
  void lay_tops();
  float estimate(size_t row);
  // Lays a row out and takes what its text was measured to take.
  void measure_row(size_t row);
  // Rows are measured from here on in `work`, which moves what is below them. What the
  // scroll holds on to stays where it is: the caret when the page is scrolled for it,
  // and otherwise the row at the top of the view.
  template <class Work>
  void held(Work work) {
    update_tops();
    const size_t row = follow_ ? model_.caret_row() : row_at(scroll_);
    const float before = tops_[row];
    work();
    update_tops();
    const float by = tops_[row] - before;
    const float most = max_scroll();
    scroll_ = std::min(std::max(scroll_ + by, 0.0f), most);
    scroll_goal_ = std::min(std::max(scroll_goal_ + by, 0.0f), most);
  }
  // Scrolls to `y` without saying what the scroll is for.
  void aim(float y);
  Box box_of(const Row& row, size_t index, float top, float text_height) const;
  float space_before(size_t index) const;
  // Takes `text_height` as what the row's text takes.
  void adopt(size_t row, float text_height);
  const Layout& layout_of(size_t row);
  Layout make_layout(size_t row, const BlockView& view);
  const Table& table_of(size_t row);
  size_t row_at(float y) const;
  size_t caret_row_towards(size_t row, int direction) const;
  size_t caret_row_with(float y) const;
  // Puts the caret at a point of a row's text.
  void place(size_t row, float x, float y, bool extend);
  void draw_row(ID2D1DeviceContext* dc, size_t row, const Box& box, const Layout& layout);
  void draw_selection(ID2D1DeviceContext* dc, size_t row, const Layout& layout, const Box& box);
  void draw_table(ID2D1DeviceContext* dc, const Table& table, const Box& box);
  void draw_marker(ID2D1DeviceContext* dc, const Row& row, const Box& box);
  IDWriteTextFormat* format(bool code, float size, DWRITE_FONT_WEIGHT weight, float line_height, bool trailing);

  Graphics& gfx_;
  EditorModel& model_;
  Theme theme_;
  float width_ = 0.0f;
  float height_ = 0.0f;
  float laid_out_width_ = -1.0f;  // the text width the measurements were made for
  bool forget_pending_ = false;

  std::vector<Measure> rows_;
  std::vector<float> tops_;       // where each row begins, and the end of the last
  float total_ = 0.0f;
  uint64_t revision_ = 0;         // of the text the rows were made for
  bool tops_stale_ = true;

  float scroll_ = 0.0f;
  float scroll_goal_ = 0.0f;
  bool follow_ = false;          // the scroll is there for the caret
  float goal_x_ = -1.0f;
  std::wstring composition_;
  bool caret_visible_ = true;
  bool focus_mode_ = false;
  ComPtr<ID2D1Layer> layer_;

  std::vector<DWRITE_HIT_TEST_METRICS> hit_metrics_;
  std::map<uint32_t, ComPtr<ID2D1SolidColorBrush>> brushes_;
  std::map<uint64_t, ComPtr<IDWriteTextFormat>> formats_;
};

}  // namespace zmora
