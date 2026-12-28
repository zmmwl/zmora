#include "editor_view.h"

#include <algorithm>
#include <cmath>

#include "utf8.h"

namespace zmora {

namespace {

constexpr float kCaretWidth = 1.5f;
constexpr float kLookAhead = 400.0f;  // rows this far outside the view are measured too

// A block of text as it is written, on a box of its own.
bool is_code_like(RowKind kind) {
  return kind == RowKind::Code || kind == RowKind::Math || kind == RowKind::Html || kind == RowKind::FrontMatter;
}

// Rows that have one position and no text of their own.
bool one_position(RowKind kind) {
  return kind == RowKind::Empty || kind == RowKind::EmptyItem || kind == RowKind::EmptyQuote;
}

float heading_scale(uint8_t level) {
  static const float kScales[7] = {1.0f, 2.25f, 1.75f, 1.5f, 1.25f, 1.0f, 1.0f};
  return kScales[std::min<int>(level, 6)];
}

float font_size(const Theme& theme, const Row& row) {
  if (row.kind == RowKind::Heading) return theme.font_size * heading_scale(row.heading_level);
  if (is_code_like(row.kind)) return theme.font_size * 0.9f;
  return theme.font_size;
}

float line_height(const Theme& theme, const Row& row) {
  const float size = font_size(theme, row);
  if (row.kind == RowKind::Heading) return size * 1.4f;
  if (is_code_like(row.kind)) return size * 1.5f;
  return theme.font_size * theme.line_height;
}

void append(std::wstring& wide, uint32_t cp) {
  if (cp <= 0xFFFF) {
    wide.push_back(static_cast<wchar_t>(cp));
    return;
  }
  const uint32_t v = cp - 0x10000;
  wide.push_back(static_cast<wchar_t>(0xD800 + (v >> 10)));
  wide.push_back(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
}

void append(std::wstring& wide, const std::wstring& text) { wide.append(text); }

uint8_t unit(float value) { return static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, value * 255.0f + 0.5f))); }

uint32_t key_of(D2D1_COLOR_F color) {
  return (static_cast<uint32_t>(unit(color.r)) << 24) | (static_cast<uint32_t>(unit(color.g)) << 16) |
         (static_cast<uint32_t>(unit(color.b)) << 8) | unit(color.a);
}

// Index of the last entry of the sorted `values` that is not above `value`.
size_t below(const std::vector<uint32_t>& values, uint32_t value) {
  return static_cast<size_t>(std::upper_bound(values.begin(), values.end(), value) - values.begin()) - 1;
}

float clamp(float value, float low, float high) { return std::min(std::max(value, low), high); }

}  // namespace

EditorView::EditorView(Graphics& gfx, EditorModel& model) : gfx_(gfx), model_(model), theme_(light_theme()) {}

void EditorView::set_theme(const Theme& theme) {
  theme_ = theme;
  // Every layout carries the colors it was made with, so none of them is any good.
  forget_pending_ = true;
}

void EditorView::set_bounds(float width, float height) {
  width_ = width;
  height_ = height;
  // The caret stays in view if the page was scrolled for it; otherwise the view stays on
  // the row it shows, as far into it as it was.
  if (follow_) show_caret(false);
}

void EditorView::forget_layouts() { forget_pending_ = true; }

void EditorView::set_composition(std::wstring text) { composition_ = std::move(text); }

float EditorView::padding() const {
  return width_ < theme_.page_width + 2.0f * theme_.page_padding ? std::max(16.0f, theme_.page_padding * 0.4f) : theme_.page_padding;
}

float EditorView::margin() const { return (width_ - std::min(theme_.page_width, width_)) / 2.0f + padding(); }

float EditorView::content_width() const {
  return std::max(std::min(theme_.page_width, width_) - 2.0f * padding(), 60.0f);
}

float EditorView::max_scroll() {
  update_tops();
  return std::max(0.0f, total_ + theme_.page_padding - height_);
}

void EditorView::scroll_to(float y) {
  follow_ = false;
  aim(y);
}

void EditorView::aim(float y) {
  scroll_goal_ = std::min(std::max(y, 0.0f), max_scroll());
  // A long way is gone in one step: there is nothing to see on the way.
  if (std::fabs(scroll_goal_ - scroll_) > height_) scroll_ = scroll_goal_;
}

bool EditorView::animate() {
  const float distance = scroll_goal_ - scroll_;
  if (std::fabs(distance) < 0.5f) {
    scroll_ = scroll_goal_;
    return false;
  }
  scroll_ += distance * 0.3f;
  return true;
}

ID2D1SolidColorBrush* EditorView::brush(D2D1_COLOR_F color) {
  const uint32_t key = key_of(color);
  const auto found = brushes_.find(key);
  if (found != brushes_.end()) return found->second.Get();
  ComPtr<ID2D1SolidColorBrush> made;
  if (FAILED(gfx_.context()->CreateSolidColorBrush(color, made.GetAddressOf()))) return nullptr;
  return brushes_.emplace(key, std::move(made)).first->second.Get();
}

// ---------------------------------------------------------------------------
// Where the rows are

// The rows are the document's again after a change. What was measured for a row that
// is still the same, on the same line, is kept; the rest is estimated.
void EditorView::reconcile() {
  const std::vector<Row>& rows = model_.rows();
  std::vector<Measure> next(rows.size());
  size_t a = 0;
  size_t b = 0;
  while (a < rows_.size() && b < rows.size()) {
    const Measure& old = rows_[a];
    const Row& row = rows[b];
    if (old.line < row.line) {
      ++a;
    } else if (old.line > row.line) {
      ++b;
    } else {
      if (old.kind == row.kind && old.length == (row.block ? row.block->content_length : 0)) next[b] = std::move(rows_[a]);
      ++a;
      ++b;
    }
  }
  rows_.swap(next);
  for (size_t i = 0; i < rows_.size(); ++i) {
    Measure& measure = rows_[i];
    const Row& row = rows[i];
    measure.line = row.line;
    measure.kind = row.kind;
    measure.length = row.block ? row.block->content_length : 0;
    if (!measure.exact) measure.height = estimate(i);
  }
  revision_ = model_.buffer().revision();
  tops_stale_ = true;
}

void EditorView::update_tops() {
  if (revision_ != model_.buffer().revision()) reconcile();
  const float width = content_width();
  if (width != laid_out_width_) {
    // The text wraps at another width: no row takes the height it took.
    if (laid_out_width_ >= 0.0f) forget_pending_ = true;
    laid_out_width_ = width;
  }
  if (tops_stale_) lay_tops();
  if (!forget_pending_) return;
  // Every row is laid out anew and may take another height. The view stays on the row it
  // shows, as far into it as it was.
  const size_t shown = row_at(scroll_);
  const float into = scroll_ - tops_[shown];
  const float was = scroll_;
  forget_pending_ = false;
  brushes_.clear();
  formats_.clear();
  layer_.Reset();
  for (size_t i = 0; i < rows_.size(); ++i) {
    rows_[i].layout.reset();
    rows_[i].table.reset();
    rows_[i].exact = false;
    rows_[i].height = estimate(i);
  }
  lay_tops();
  const float most = std::max(0.0f, total_ + theme_.page_padding - height_);
  scroll_ = std::min(std::max(tops_[shown] + into, 0.0f), most);
  scroll_goal_ = std::min(std::max(scroll_goal_ + scroll_ - was, 0.0f), most);
}

void EditorView::lay_tops() {
  tops_.resize(rows_.size() + 1);
  // Room above the first row, as below the last.
  float y = theme_.page_padding;
  for (size_t i = 0; i < rows_.size(); ++i) {
    tops_[i] = y;
    y += std::max(rows_[i].height, 0.0f);
  }
  tops_[rows_.size()] = y;
  total_ = y;
  tops_stale_ = false;
}

float EditorView::space_before(size_t index) const {
  const std::vector<Row>& rows = model_.rows();
  const Row& row = rows[index];
  const Row* previous = index > 0 ? &rows[index - 1] : nullptr;
  const float em = theme_.font_size;
  const float gap = 0.8f * em;
  switch (row.kind) {
    case RowKind::Paragraph:
      // Items of a list follow each other closely, and so do the paragraphs of a quote.
      if (row.item_start) return 0.0f;
      if (row.quote && previous && previous->quote == row.quote) return 0.4f * em;
      return previous ? gap : 0.0f;
    case RowKind::Heading:
      if (!previous) return 0.0f;
      return row.heading_level <= 2 ? 1.0f * em : row.heading_level == 3 ? 1.2f * em : 0.8f * em;
    case RowKind::Empty:
    case RowKind::EmptyItem:
    case RowKind::EmptyQuote:
      return 0.0f;
    case RowKind::Rule:
      return previous ? 1.2f * em : 0.0f;
    default:
      return previous ? gap : 0.0f;
  }
}

// Where a row is drawn. `top` is where it begins, margin included; what comes around
// its text is as much a part of the row as the text.
EditorView::Box EditorView::box_of(const Row& row, size_t index, float top, float text_height) const {
  const float em = theme_.font_size;
  Box box;
  const float column = margin() + content_width();
  const float left = std::min(margin() + static_cast<float>(row.indent) * theme_.indent * em, column - 60.0f);
  box.width = std::max(column - left, 60.0f);
  box.x = left;
  float above = 0.0f;
  float below = 0.0f;
  float after = 0.0f;
  switch (row.kind) {
    case RowKind::Heading:
      if (row.heading_level <= 2) {
        below = 0.3f * em + 1.0f;  // room under the text, and the rule under that
        after = 1.0f * em;
      } else {
        after = 0.5f * em;
      }
      break;
    case RowKind::Code:
    case RowKind::Math:
    case RowKind::Html:
    case RowKind::FrontMatter:
      above = 0.75f * em;
      below = 0.75f * em;
      box.frame_left = left - 1.0f;
      box.frame_width = box.width + 2.0f;
      box.x = left + em + 1.0f;
      box.width = std::max(box.width - 2.0f * em - 2.0f, 60.0f);
      break;
    case RowKind::Rule:
      text_height = 1.0f;  // the line is all the row shows
      break;
    default:
      break;
  }
  const float before = space_before(index);
  box.top = top + before;
  box.text_top = box.top + above;
  box.frame_height = above + text_height + below;
  box.height = before + box.frame_height + after;
  return box;
}

float EditorView::estimate(size_t index) {
  const Row& row = model_.rows()[index];
  if (row.kind == RowKind::Table) {
    size_t lines = 0;
    for (const TableRow& table_row : row.block->rows) {
      if (!table_row.delimiter) ++lines;
    }
    return box_of(row, index, 0.0f, static_cast<float>(std::max<size_t>(lines, 1)) * theme_.font_size * (theme_.line_height + 1.0f)).height;
  }
  const float width = box_of(row, index, 0.0f, 0.0f).width;
  const size_t bytes = row.block ? row.block->content_length : 0;
  const size_t lines = row.block ? row.block->content_line_count : 0;
  // A character is about half an em wide.
  const float per_line = std::max(width / (font_size(theme_, row) * 0.5f), 8.0f);
  const float count = std::max({static_cast<float>(lines), std::ceil(static_cast<float>(bytes) / per_line), 1.0f});
  return box_of(row, index, 0.0f, count * line_height(theme_, row)).height;
}

void EditorView::measure_row(size_t index) {
  const Row& row = model_.rows()[index];
  if (row.kind == RowKind::Table) {
    table_of(index);
  } else if (row.kind == RowKind::Rule) {
    adopt(index, 0.0f);
  } else {
    layout_of(index);
  }
}

// Takes `text_height` as what the row's text was measured to take.
void EditorView::adopt(size_t index, float text_height) {
  Measure& measure = rows_[index];
  const float height = box_of(model_.rows()[index], index, 0.0f, text_height).height;
  if (!measure.exact || height != measure.height) {
    measure.height = height;
    measure.exact = true;
    tops_stale_ = true;
  }
}

// ---------------------------------------------------------------------------
// Text layouts

IDWriteTextFormat* EditorView::format(bool code, float size, DWRITE_FONT_WEIGHT weight, float line, bool trailing) {
  const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(size * 8.0f + 0.5f)) << 48) |
                       (static_cast<uint64_t>(weight) << 32) | (static_cast<uint64_t>(static_cast<uint32_t>(line * 8.0f + 0.5f)) << 16) |
                       (code ? 2u : 0u) | (trailing ? 1u : 0u);
  const auto found = formats_.find(key);
  if (found != formats_.end()) return found->second.Get();
  ComPtr<IDWriteTextFormat> made;
  if (FAILED(gfx_.write()->CreateTextFormat(code ? L"Consolas" : L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, size, L"", made.GetAddressOf()))) {
    return nullptr;
  }
  // Lines of one height, with the text in the middle of them.
  const float ascent = size * (code ? 0.94f : 1.08f);
  const float natural = size * (code ? 1.17f : 1.33f);
  made->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, line, ascent + std::max(0.0f, line - natural) / 2.0f);
  made->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  if (trailing) made->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
  return formats_.emplace(key, std::move(made)).first->second.Get();
}

EditorView::Layout EditorView::make_layout(size_t index, const BlockView& view) {
  const Row& row = model_.rows()[index];
  const bool code = is_code_like(row.kind);
  const bool heading = row.kind == RowKind::Heading;
  const float size = font_size(theme_, row);
  const float line = line_height(theme_, row);
  Layout lay;
  lay.text = view.text;

  // An input method's text goes where the caret is: before that character.
  size_t composition_at = static_cast<size_t>(-1);
  const uint32_t composition_length = static_cast<uint32_t>(composition_.size());
  if (composition_length) {
    const uint32_t content =
        static_cast<uint32_t>(std::min(model_.document().parse().content_offset(*row.block, model_.caret()), row.block->content_length));
    composition_at = std::min(below(view.offsets, content), view.offsets.size() - 1);
    lay.composing = true;
  }
  const size_t end = view.text.size();
  for (size_t at = 0; at < end;) {
    if (lay.bytes.size() == composition_at) append(lay.wide, composition_);
    lay.units.push_back(static_cast<uint32_t>(lay.wide.size()));
    lay.bytes.push_back(static_cast<uint32_t>(at));
    // The view counts a character as long as its lead byte says, cut short or not.
    const size_t length = std::min<size_t>(utf8_seq_len(static_cast<unsigned char>(view.text[at])), end - at);
    size_t decoded = 0;
    append(lay.wide, utf8_decode(view.text.substr(at, length), decoded));
    at += length;
  }
  if (lay.bytes.size() == composition_at) append(lay.wide, composition_);
  lay.units.push_back(static_cast<uint32_t>(lay.wide.size()));

  const float width = std::max(box_of(row, index, 0.0f, 0.0f).width, 1.0f);
  const DWRITE_FONT_WEIGHT base_weight = heading ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
  ComPtr<IDWriteTextLayout> text;
  if (!lay.wide.empty()) {
    gfx_.write()->CreateTextLayout(lay.wide.data(), static_cast<UINT32>(lay.wide.size()), format(code, size, base_weight, line, false),
                                   width, 65536.0f, text.GetAddressOf());
  }
  if (!text) {
    lay.height = line;
    lay.line_height = line;
    return lay;
  }
  lay.layout = std::move(text);

  D2D1_COLOR_F color = heading ? theme_.heading : row.kind == RowKind::Math ? theme_.math : code ? theme_.code_text : theme_.text;
  const auto style = [&](uint32_t start, uint32_t length, uint32_t flags) {
    if (length == 0) return;
    const DWRITE_TEXT_RANGE range = DWRITE_TEXT_RANGE{start, length};
    float run_size = size;
    bool mono = code;
    DWRITE_FONT_WEIGHT weight = base_weight;
    DWRITE_FONT_STYLE slope = DWRITE_FONT_STYLE_NORMAL;
    D2D1_COLOR_F run_color = color;
    D2D1_COLOR_F back{0.0f, 0.0f, 0.0f, 0.0f};
    if (flags & kViewCode) {
      mono = true;
      run_size = theme_.font_size * 0.9f;
      run_color = theme_.code_text;
      back = theme_.inline_code_back;
    }
    if (flags & kViewBold) weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
    if (flags & kViewItalic) slope = DWRITE_FONT_STYLE_ITALIC;
    if (flags & kViewLink) run_color = theme_.link;
    if (flags & kViewMath) {
      mono = true;
      run_color = theme_.math;
    }
    if (flags & kViewImage) run_color = theme_.image;
    if ((flags & (kViewHtml | kViewFootnote | kViewLiteral)) != 0) run_color = theme_.source;
    if (flags & kViewHighlight) back = theme_.highlight;
    if (flags & kViewRevealed) {
      run_color = theme_.revealed;
      if (back.a == 0.0f) back = theme_.revealed_back;
    }
    lay.layout->SetFontFamilyName(mono ? L"Consolas" : L"Segoe UI", range);
    lay.layout->SetFontSize(run_size, range);
    lay.layout->SetFontWeight(weight, range);
    lay.layout->SetFontStyle(slope, range);
    lay.layout->SetStrikethrough((flags & kViewStrike) != 0 ? TRUE : FALSE, range);
    lay.layout->SetDrawingEffect(brush(run_color), range);
    if (back.a > 0.0f) lay.backs.push_back(Layout::Back{start, length, back});
  };
  for (const ViewRun& run : view.runs) {
    if (run.end <= run.start) continue;
    const size_t from = static_cast<size_t>(std::lower_bound(lay.bytes.begin(), lay.bytes.end(), run.start) - lay.bytes.begin());
    const size_t to = static_cast<size_t>(std::lower_bound(lay.bytes.begin(), lay.bytes.end(), run.end) - lay.bytes.begin());
    style(lay.units[from], lay.units[to] - lay.units[from], run.flags);
  }
  // What is being composed is text that is not settled yet.
  if (composition_length) {
    const uint32_t start = lay.units[std::min(composition_at, lay.bytes.size())] - composition_length;
    const DWRITE_TEXT_RANGE range = DWRITE_TEXT_RANGE{start, composition_length};
    lay.layout->SetUnderline(TRUE, range);
    lay.layout->SetDrawingEffect(brush(theme_.text), range);
  }

  DWRITE_TEXT_METRICS metrics = {};
  lay.layout->GetMetrics(&metrics);
  lay.height = metrics.height > 0.0f ? metrics.height : line;
  DWRITE_LINE_METRICS first = {};
  UINT32 count = 0;
  lay.layout->GetLineMetrics(&first, 1, &count);
  lay.line_height = count ? first.height : line;
  return lay;
}

const EditorView::Layout& EditorView::layout_of(size_t index) {
  Measure& measure = rows_[index];
  const bool active = index == model_.caret_row();
  // The row the caret is in shows what it hides otherwise.
  const BlockView& view = active ? model_.active_view() : model_.view(index);
  const bool composing = active && !composition_.empty();
  if (!measure.layout || measure.layout->text != view.text || measure.layout->composing != composing) {
    measure.layout = std::make_unique<Layout>(make_layout(index, view));
  }
  adopt(index, measure.layout->height);
  return *measure.layout;
}

// A table is laid out cell by cell. Its columns are as wide as their widest cell needs,
// and narrower only once there is no room for that on the page.
const EditorView::Table& EditorView::table_of(size_t index) {
  Measure& measure = rows_[index];
  const Row& row = model_.rows()[index];
  const Block& block = *row.block;
  const size_t last = std::min(block.line_end, model_.buffer().line_count()) - 1;
  std::string source = model_.buffer().substring(TextPos(block.line_start, 0), TextPos(last, model_.buffer().line(last).size()));
  if (!measure.table || measure.table->text != source) {
    auto table = std::make_unique<Table>();
    table->text = std::move(source);
    const float em = theme_.font_size;
    const float pad = 0.8f * em;
    const float edge = 1.0f;
    const float room = content_width();
    const float line = em * theme_.line_height;

    // The layout of one cell, `width` wide at the most.
    const auto make_cell = [&](size_t r, const TableCell& cell, float width) {
      const std::string_view line_text = model_.buffer().line(block.line_start + r);
      const BlockView view = make_block_view(line_text, block.inlines, cell.inline_root, cell.start, cell.end, kNone);
      const std::u16string narrow = utf8_to_utf16(view.text);
      const std::wstring wide(narrow.begin(), narrow.end());
      ComPtr<IDWriteTextLayout> layout;
      if (wide.empty()) return layout;
      const bool head = r == 0;
      gfx_.write()->CreateTextLayout(wide.data(), static_cast<UINT32>(wide.size()),
                                     format(false, em, head ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, line, false),
                                     std::max(width, 1.0f), 65536.0f, layout.GetAddressOf());
      if (layout) {
        const DWRITE_TEXT_ALIGNMENT alignment = cell.alignment == Align::Center             ? DWRITE_TEXT_ALIGNMENT_CENTER
                                                : cell.alignment == Align::Right          ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                                                           : DWRITE_TEXT_ALIGNMENT_LEADING;
        layout->SetTextAlignment(alignment);
      }
      return layout;
    };
    const auto size_of = [](const ComPtr<IDWriteTextLayout>& layout) {
      DWRITE_TEXT_METRICS metrics = {};
      if (layout) layout->GetMetrics(&metrics);
      return D2D1_SIZE_F{metrics.width, metrics.height};
    };

    const size_t columns = block.columns;
    std::vector<float> wanted(columns, 0.0f);
    std::vector<size_t> source_rows;
    for (size_t r = 0; r < block.rows.size(); ++r) {
      const TableRow& table_row = block.rows[r];
      if (table_row.delimiter) continue;
      std::vector<ComPtr<IDWriteTextLayout>> cells;
      float height = 0.0f;
      for (size_t c = 0; c < table_row.cells.size(); ++c) {
        cells.push_back(make_cell(r, table_row.cells[c], room));
        const D2D1_SIZE_F size = size_of(cells.back());
        if (c < columns) wanted[c] = std::max(wanted[c], size.width);
        height = std::max(height, size.height);
      }
      table->cells.push_back(std::move(cells));
      table->heights.push_back(height);
      source_rows.push_back(r);
    }

    table->widths = wanted;
    float total = edge;
    for (const float width : wanted) total += width + 2.0f * pad + edge;
    const float least = 4.0f * em;  // no column is squeezed below this
    float can_give = 0.0f;
    for (const float width : wanted) can_give += std::max(width - least, 0.0f);
    if (total > room && can_give > 0.0f) {
      const float give = std::min(total - room, can_give);
      for (size_t c = 0; c < columns; ++c) {
        table->widths[c] = wanted[c] - give * std::max(wanted[c] - least, 0.0f) / can_give;
      }
    }
    // Every cell is laid out again at the width of its column, which is where its text
    // is placed, and wrapped if the column is narrower than the cell wanted.
    for (size_t r = 0; r < table->cells.size(); ++r) {
      const TableRow& table_row = block.rows[source_rows[r]];
      float height = 0.0f;
      for (size_t c = 0; c < table->cells[r].size(); ++c) {
        table->cells[r][c] = make_cell(source_rows[r], table_row.cells[c], c < columns ? table->widths[c] : room);
        height = std::max(height, size_of(table->cells[r][c]).height);
      }
      table->heights[r] = height;
    }
    table->height = edge;
    for (float& height : table->heights) {
      height += 2.0f * pad;
      table->height += height + edge;
    }
    measure.table = std::move(table);
  }
  adopt(index, measure.table->height);
  return *measure.table;
}

// ---------------------------------------------------------------------------
// Pixels and positions

size_t EditorView::row_at(float y) const {
  if (tops_.size() < 2) return 0;
  const size_t at = static_cast<size_t>(std::upper_bound(tops_.begin(), tops_.end() - 1, y) - tops_.begin());
  return std::min(at > 0 ? at - 1 : 0, tops_.size() - 2);
}

size_t EditorView::caret_row_towards(size_t row, int direction) const {
  const std::vector<Row>& rows = model_.rows();
  for (size_t at = row; at < rows.size(); at = direction > 0 ? at + 1 : at - 1) {
    if (at != row && model_.holds_caret(rows[at])) return at;
    if (direction < 0 && at == 0) break;
  }
  return row;
}

// The row the caret belongs in for a place in the document: the one the place is in,
// or the next one after it, that holds a caret.
size_t EditorView::caret_row_with(float y) const {
  const std::vector<Row>& rows = model_.rows();
  const size_t start = row_at(y);
  for (size_t at = start; at < rows.size(); ++at) {
    if (model_.holds_caret(rows[at]) && tops_[at] + rows_[at].height > y) return at;
  }
  for (size_t at = std::min(start + 1, rows.size()); at-- > 0;) {
    if (model_.holds_caret(rows[at])) return at;
  }
  return start;
}

void EditorView::place(size_t index, float x, float y, bool extend) {
  const Row& row = model_.rows()[index];
  const Layout& lay = layout_of(index);
  // A row with one position, or without text, has the caret where it is whatever the point is.
  if (one_position(row.kind) || !row.block || !lay.layout) {
    model_.place_caret(index, 0, extend);
    return;
  }
  DWRITE_HIT_TEST_METRICS metrics = {};
  BOOL trailing = FALSE;
  BOOL inside = FALSE;
  lay.layout->HitTestPoint(clamp(x, 0.0f, static_cast<float>(lay.layout->GetMaxWidth())), clamp(y, 0.0f, std::max(lay.height, 0.0f)),
                           &trailing, &inside, &metrics);
  // In UTF-16 the caret is on the far edge of the character that was hit.
  const uint32_t edge = metrics.textPosition + (trailing ? 1u : 0u);
  size_t display = below(lay.units, edge);
  if (trailing && lay.units[display] < edge) ++display;  // a character that takes two units
  model_.place_caret(index, std::min(display, lay.units.size() - 1), extend);
}

D2D1_RECT_F EditorView::caret_box() {
  update_tops();
  const size_t index = model_.caret_row();
  const Row& row = model_.rows()[index];
  const Layout& lay = layout_of(index);
  update_tops();
  const Box box = box_of(row, index, tops_[index], lay.height);
  float x = box.x;
  float y = box.text_top;
  float height = line_height(theme_, row);
  if (lay.layout && row.block && !one_position(row.kind)) {
    const BlockView& view = model_.active_view();
    const uint32_t content =
        static_cast<uint32_t>(std::min(model_.document().parse().content_offset(*row.block, model_.caret()), row.block->content_length));
    const uint32_t position = lay.units[std::min(below(view.offsets, content), lay.units.size() - 1)];
    DWRITE_HIT_TEST_METRICS metrics = {};
    float local_x = 0.0f;
    float local_y = 0.0f;
    if (SUCCEEDED(lay.layout->HitTestTextPosition(position, FALSE, &local_x, &local_y, &metrics)) && metrics.height > 0.0f) {
      x = box.x + local_x;
      y = box.text_top + local_y;
      height = metrics.height;
    }
  }
  return D2D1::RectF(x, y, x + kCaretWidth, y + height);
}

void EditorView::press(float x, float y, bool extend) {
  update_tops();
  const float document_y = y + scroll_;
  const size_t index = row_at(document_y);
  const Row& row = model_.rows()[index];
  const Layout& lay = layout_of(index);
  const Box box = box_of(row, index, tops_[index], lay.height);
  place(index, x - box.x, document_y - box.text_top, extend);
  reset_goal();
}

void EditorView::drag(float x, float y) { press(x, y, true); }

void EditorView::select_word() {
  update_tops();
  model_.select_word();
  reset_goal();
}

void EditorView::select_row() {
  update_tops();
  model_.select_row();
  reset_goal();
}

void EditorView::move_vertical(int lines, bool extend) {
  const D2D1_RECT_F caret = caret_box();
  if (goal_x_ < 0.0f) goal_x_ = caret.left;
  const size_t index = model_.caret_row();
  const Row& row = model_.rows()[index];
  const Layout& lay = *rows_[index].layout;  // laid out along with the caret
  const Box box = box_of(row, index, tops_[index], lay.height);
  const float step = std::max(lay.line_height, 1.0f);
  const int line = lay.layout ? static_cast<int>((caret.top - box.text_top) / step) : 0;
  const int target = line + lines;
  // Within the row the caret goes a line at a time: lines are all as high.
  if (lay.layout && target >= 0 && static_cast<float>(target + 1) * step <= lay.height) {
    place(index, goal_x_ - box.x, (static_cast<float>(target) + 0.5f) * step, extend);
    return;
  }
  // Past it: the first line of the row below, or the last of the row above.
  const size_t next = caret_row_towards(index, lines);
  if (next == index) {
    if (lines > 0) {
      model_.move_end(extend);
    } else {
      model_.move_home(extend);
    }
    return;
  }
  const Row& other = model_.rows()[next];
  const Layout& other_layout = layout_of(next);
  const Box other_box = box_of(other, next, tops_[next], other_layout.height);
  const float y = lines > 0 ? other_layout.line_height * 0.5f : std::max(other_layout.height - other_layout.line_height * 0.5f, 0.0f);
  place(next, goal_x_ - other_box.x, y, extend);
}

void EditorView::page(int direction, bool extend) {
  if (goal_x_ < 0.0f) goal_x_ = caret_box().left;
  const float travel = std::max(height_ - 2.0f * theme_.page_padding, 100.0f);
  // The rows a page away are measured, so that a page is what they take.
  held([&] {
    const std::vector<Row>& rows = model_.rows();
    float left = travel;
    for (size_t at = model_.caret_row(); left > 0.0f && (direction > 0 ? at + 1 < rows.size() : at > 0); left -= rows_[at].height) {
      at = direction > 0 ? at + 1 : at - 1;
      measure_row(at);
    }
  });
  const float from = caret_box().top;
  const float target = clamp(from + static_cast<float>(direction) * travel, 0.0f, total_);
  scroll_to(scroll_ + static_cast<float>(direction) * travel);
  const size_t index = caret_row_with(target);
  const Row& row = model_.rows()[index];
  const Layout& lay = layout_of(index);
  const Box box = box_of(row, index, tops_[index], lay.height);
  place(index, goal_x_ - box.x, target - box.text_top, extend);
}

void EditorView::show_caret(bool typewriter) {
  follow_ = true;
  // Rows are measured as they are drawn, and those that never came into view are only
  // estimated. What will be in view with the caret is measured first, so that where
  // the scroll goes is where the rows are.
  held([&] {
    const std::vector<Row>& rows = model_.rows();
    for (const int towards : {-1, 1}) {
      float left = height_ + (towards < 0 ? kLookAhead : 0.0f);
      for (size_t at = model_.caret_row(); left > 0.0f && (towards > 0 ? at + 1 < rows.size() : at > 0); left -= rows_[at].height) {
        at = towards > 0 ? at + 1 : at - 1;
        measure_row(at);
      }
    }
  });
  const D2D1_RECT_F caret = caret_box();
  if (typewriter && total_ > height_) {
    aim((caret.top + caret.bottom) * 0.5f - height_ * 0.5f);
    return;
  }
  // Measured against where the scroll is going, so that it does not turn back on itself.
  const float room = theme_.page_padding;
  if (caret.top < scroll_goal_ + room) {
    // The caret starts below its row's top, and the page has its margin above the first
    // rows: with the caret among those, the top is where the scroll goes.
    aim(caret.top < 2.0f * room ? 0.0f : caret.top - room);
  } else if (caret.bottom > scroll_goal_ + height_ - 1.5f * room) {
    aim(caret.bottom - height_ + 1.5f * room);
  }
}

// ---------------------------------------------------------------------------
// Drawing

void EditorView::draw(ID2D1DeviceContext* dc) {
  const std::vector<Row>& rows = model_.rows();
  // The rows that come into view are measured before anything is drawn: where they are
  // once measured is where they are drawn, and the scroll is right for them from the
  // first frame.
  held([&] {
    for (size_t index = row_at(scroll_ - kLookAhead), last = row_at(scroll_ + height_ + kLookAhead); index <= last && index < rows.size();
         ++index) {
      measure_row(index);
    }
  });

  const float page_width = std::min(theme_.page_width, width_);
  const float left = margin() - padding();
  dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, width_, height_), brush(theme_.window));
  dc->FillRectangle(D2D1::RectF(left, 0.0f, left + page_width, height_), brush(theme_.page));
  dc->DrawRectangle(D2D1::RectF(left + 0.5f, 0.0f, left + page_width - 0.5f, height_), brush(theme_.page_edge));

  const size_t caret_row = model_.caret_row();
  // `others` draws only the rows the caret is not in.
  const auto pass = [&](bool others) {
    dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -scroll_));
    for (size_t index = row_at(scroll_ - kLookAhead), last = row_at(scroll_ + height_ + kLookAhead); index <= last && index < rows.size();
         ++index) {
      if (focus_mode_ && (index != caret_row) != others) continue;
      const Row& row = rows[index];
      const float top = tops_[index];
      if (row.kind == RowKind::Table) {
        draw_table(dc, table_of(index), box_of(row, index, top, 0.0f));
      } else if (row.kind == RowKind::Rule) {
        const Box box = box_of(row, index, top, 0.0f);
        dc->FillRectangle(D2D1::RectF(box.x, box.text_top, box.x + box.width, box.text_top + 1.0f), brush(theme_.rule));
      } else {
        const Layout& lay = layout_of(index);
        draw_row(dc, index, box_of(row, index, top, lay.height), lay);
      }
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
  };
  if (!focus_mode_) {
    pass(false);
  } else {
    // In the focus mode the other rows are drawn through a layer, faded.
    if (!layer_) dc->CreateLayer(layer_.GetAddressOf());
    const D2D1_LAYER_PARAMETERS1 faded = D2D1::LayerParameters1(D2D1::RectF(0.0f, 0.0f, width_, height_), nullptr,
                                                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 0.4f);
    dc->PushLayer(faded, layer_.Get());
    pass(true);
    dc->PopLayer();
    pass(false);
  }
  dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -scroll_));
  if (caret_visible_) dc->FillRectangle(caret_box(), brush(theme_.caret));
  dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

void EditorView::draw_marker(ID2D1DeviceContext* dc, const Row& row, const Box& box) {
  const Block& item = *row.item;
  // Only the row an item begins on carries its marker.
  if (item.line_start != row.block->line_start) return;
  const float em = theme_.font_size;
  const float line = line_height(theme_, row);
  std::wstring marker;
  if (item.parent && item.parent->list_kind == ListKind::Ordered) {
    marker = std::to_wstring(row.number) + (item.parent->list_marker == ')' ? L")" : L".");
  } else {
    size_t depth = 0;
    for (const Block* b = row.block; b; b = b->parent) {
      if (b->type == BlockType::ListItem) ++depth;
    }
    static const wchar_t* const kBullets[] = {L"\x2022", L"\x25E6", L"\x25AA"};
    marker = kBullets[(depth - 1) % 3];
  }
  const float right = box.x - 0.6f * em;
  const D2D1_RECT_F rect = D2D1::RectF(right - 4.0f * em, box.text_top, right, box.text_top + line);
  dc->DrawText(marker.c_str(), static_cast<UINT32>(marker.size()), format(false, em, DWRITE_FONT_WEIGHT_NORMAL, line, true), rect,
               brush(theme_.text), D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}

void EditorView::draw_selection(ID2D1DeviceContext* dc, size_t index, const Layout& lay, const Box& box) {
  if (!model_.has_selection()) return;
  const Row& row = model_.rows()[index];
  const TextPos from = std::min(model_.anchor(), model_.caret());
  const TextPos to = std::max(model_.anchor(), model_.caret());
  const TextPos start = model_.row_start(index);
  const TextPos end = model_.row_end(index);
  ID2D1SolidColorBrush* fill = brush(theme_.selection);
  // A row with one position is in the selection or out of it, and shows a blank of its own.
  if (one_position(row.kind) || !row.block || !lay.layout) {
    if (start < to && end > from) {
      dc->FillRectangle(D2D1::RectF(box.x, box.text_top, box.x + theme_.font_size, box.text_top + lay.line_height), fill);
    }
    return;
  }
  if (to <= start || from >= end) return;
  const Block& block = *row.block;
  const uint32_t from_content = from <= start ? 0u : static_cast<uint32_t>(model_.document().parse().content_offset(block, from));
  const uint32_t to_content = to >= end ? static_cast<uint32_t>(block.content_length)
                                         : static_cast<uint32_t>(model_.document().parse().content_offset(block, to));
  // Shown characters, from the first at or after where the selection begins to the last
  // at or before where it ends.
  const BlockView& view = index == model_.caret_row() ? model_.active_view() : model_.view(index);
  const size_t a = static_cast<size_t>(std::lower_bound(view.offsets.begin(), view.offsets.end(), from_content) - view.offsets.begin());
  const size_t b = below(view.offsets, to_content);
  if (b <= a) return;
  const uint32_t position = lay.units[std::min(a, lay.units.size() - 1)];
  const uint32_t length = lay.units[std::min(b, lay.units.size() - 1)] - position;
  UINT32 count = 0;
  lay.layout->HitTestTextRange(position, length, 0.0f, 0.0f, nullptr, 0, &count);
  if (count == 0) return;
  hit_metrics_.resize(count);
  lay.layout->HitTestTextRange(position, length, 0.0f, 0.0f, hit_metrics_.data(), count, &count);
  for (UINT32 i = 0; i < count; ++i) {
    const DWRITE_HIT_TEST_METRICS& metrics = hit_metrics_[i];
    dc->FillRectangle(D2D1::RectF(box.x + metrics.left, box.text_top + metrics.top, box.x + metrics.left + metrics.width,
                                  box.text_top + metrics.top + metrics.height),
                      fill);
  }
}

void EditorView::draw_table(ID2D1DeviceContext* dc, const Table& table, const Box& box) {
  const float pad = 0.8f * theme_.font_size;
  float width = 1.0f;
  for (const float column : table.widths) width += column + 2.0f * pad + 1.0f;
  const float left = box.x;
  ID2D1SolidColorBrush* edge = brush(theme_.table_edge);
  ID2D1SolidColorBrush* text = brush(theme_.text);
  if (!table.heights.empty()) {
    dc->FillRectangle(D2D1::RectF(left, box.top, left + width, box.top + table.heights[0]), brush(theme_.table_head));
  }
  float y = box.top;
  for (size_t r = 0; r < table.cells.size(); ++r) {
    float x = left + 1.0f;
    for (size_t c = 0; c < table.cells[r].size(); ++c) {
      if (table.cells[r][c]) {
        dc->DrawTextLayout(D2D1::Point2F(x + pad, y + pad), table.cells[r][c].Get(), text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
      }
      x += (c < table.widths.size() ? table.widths[c] : 0.0f) + 2.0f * pad + 1.0f;
    }
    y += table.heights[r] + 1.0f;
    // The line under a row, a heavier one under the heading row.
    const float thickness = r == 0 ? 2.0f : 1.0f;
    dc->FillRectangle(D2D1::RectF(left, y - thickness, left + width, y), edge);
  }
  float x = left;
  dc->FillRectangle(D2D1::RectF(x, box.top, x + 1.0f, y), edge);
  for (const float column : table.widths) {
    x += column + 2.0f * pad + 1.0f;
    dc->FillRectangle(D2D1::RectF(x, box.top, x + 1.0f, y), edge);
  }
}

void EditorView::draw_row(ID2D1DeviceContext* dc, size_t index, const Box& box, const Layout& lay) {
  const std::vector<Row>& rows = model_.rows();
  const Row& row = rows[index];
  const float em = theme_.font_size;

  if (box.frame_width > 0.0f) {
    const D2D1_ROUNDED_RECT frame = D2D1::RoundedRect(
        D2D1::RectF(box.frame_left, box.top, box.frame_left + box.frame_width, box.top + box.frame_height), 6.0f, 6.0f);
    dc->FillRoundedRectangle(frame, brush(theme_.code_back));
    dc->DrawRoundedRectangle(frame, brush(theme_.code_edge), 1.0f);
  }

  // A quote has a bar for every quote around the row, as long as the quote is.
  if (row.quote) {
    size_t quotes = 0;
    for (const Block* b = row.block; b; b = b->parent) {
      if (b->type == BlockType::Blockquote) ++quotes;
    }
    const bool first = index == 0 || rows[index - 1].quote != row.quote;
    const bool last = index + 1 >= rows.size() || rows[index + 1].quote != row.quote;
    const float top = first ? box.text_top : box.top;
    const float bottom = last ? box.text_top + lay.height : box.top + box.height;
    const float step = theme_.indent * em;
    for (size_t level = 0; level < quotes; ++level) {
      const float x = box.x - static_cast<float>(level) * step - em - 4.0f;
      dc->FillRectangle(D2D1::RectF(x, top, x + 4.0f, std::max(bottom, top)), brush(theme_.quote_bar));
    }
  }

  if (row.item) draw_marker(dc, row, box);

  if (lay.layout) {
    // What lies behind the text of some runs: inline code, a highlight.
    for (const Layout::Back& back : lay.backs) {
      UINT32 count = 0;
      lay.layout->HitTestTextRange(back.start, back.length, 0.0f, 0.0f, nullptr, 0, &count);
      if (count == 0) continue;
      hit_metrics_.resize(count);
      lay.layout->HitTestTextRange(back.start, back.length, 0.0f, 0.0f, hit_metrics_.data(), count, &count);
      ID2D1SolidColorBrush* fill = brush(back.color);
      for (UINT32 i = 0; i < count; ++i) {
        const DWRITE_HIT_TEST_METRICS& metrics = hit_metrics_[i];
        dc->FillRectangle(D2D1::RectF(box.x + metrics.left, box.text_top + metrics.top, box.x + metrics.left + metrics.width,
                                      box.text_top + metrics.top + metrics.height),
                          fill);
      }
    }
  }

  draw_selection(dc, index, lay, box);

  if (lay.layout) {
    dc->DrawTextLayout(D2D1::Point2F(box.x, box.text_top), lay.layout.Get(), brush(theme_.text), D2D1_DRAW_TEXT_OPTIONS_CLIP);
  } else if (row.kind == RowKind::Toc) {
    // Until the contents are made, where they go is marked.
    const float line = line_height(theme_, row);
    dc->DrawText(L"[TOC]", 5, format(false, em, DWRITE_FONT_WEIGHT_SEMI_BOLD, line, false),
                 D2D1::RectF(box.x, box.text_top, box.x + box.width, box.text_top + line), brush(theme_.source), D2D1_DRAW_TEXT_OPTIONS_CLIP,
                 DWRITE_MEASURING_MODE_NATURAL);
  }

  // The rule under a heading of the first two levels.
  if (row.kind == RowKind::Heading && row.heading_level <= 2) {
    const float y = box.text_top + lay.height + 0.3f * em;
    dc->FillRectangle(D2D1::RectF(box.x, y, box.x + box.width, y + 1.0f), brush(theme_.rule));
  }
}

}  // namespace zmora
