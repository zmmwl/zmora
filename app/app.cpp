#include "app.h"

#include <algorithm>
#include <cmath>

#include "text_query.h"
#include "utf8.h"
#include <shellapi.h>
#include <windowsx.h>

namespace zmora {

namespace {

constexpr wchar_t kWindowClass[] = L"zmora.Window";
constexpr float kScrollbarWidth = 10.0f;
constexpr float kScrollbarThumb = 6.0f;
constexpr float kScrollbarLeastThumb = 24.0f;

std::wstring composition_string(HWND window, DWORD kind) {
  const HIMC context = ImmGetContext(window);
  if (!context) return std::wstring();
  const int bytes = ImmGetCompositionStringW(context, kind, nullptr, 0);
  std::wstring text(bytes > 0 ? static_cast<size_t>(bytes) / sizeof(wchar_t) : 0u, L'\0');
  if (!text.empty()) ImmGetCompositionStringW(context, kind, text.data(), bytes);
  ImmReleaseContext(window, context);
  return text;
}

}  // namespace

App::App() : view_(gfx_, model_), theme_(light_theme()) {}

App::~App() = default;

int App::run(const std::wstring& open) {
  instance_ = GetModuleHandleW(nullptr);
  WNDCLASSEXW type = {};
  type.cbSize = sizeof(type);
  type.style = CS_DBLCLKS;
  type.lpfnWndProc = on_message;
  type.hInstance = instance_;
  type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  type.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  type.hIconSm = type.hIcon;
  type.lpszClassName = kWindowClass;
  RegisterClassExW(&type);

  const float scale = GetDpiForSystem() / 96.0f;
  window_ = CreateWindowExW(0, kWindowClass, L"zmora", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                            static_cast<int>(1180.0f * scale), static_cast<int>(880.0f * scale), nullptr, nullptr, instance_, this);
  if (!window_) return 1;
  if (!gfx_.init(window_)) {
    DestroyWindow(window_);
    return 1;
  }
  gfx_.set_dpi(static_cast<float>(GetDpiForWindow(window_)));
  view_.set_theme(theme_);
  create_menu();
  model_.load("");
  layout();
  DragAcceptFiles(window_, TRUE);
  if (!open.empty()) load_file(open);
  update_title();
  update_status();
  ShowWindow(window_, SW_SHOWDEFAULT);
  if (drive_) SetTimer(window_, kDriveTimer, 180, nullptr);

  MSG message;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    // A scripted run brings the characters themselves and says which modifier keys are down.
    if (!drive_) TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return static_cast<int>(message.wParam);
}

LRESULT CALLBACK App::on_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  App* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    app->window_ = window;
  }
  return app ? app->handle(message, wparam, lparam) : DefWindowProcW(window, message, wparam, lparam);
}

LRESULT App::handle(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_SIZE: layout(); frame(); return 0;
    case WM_PAINT: render(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SETFOCUS:
      focused_ = true;
      caret_on_ = true;
      SetTimer(window_, kCaretTimer, 530, nullptr);
      frame();
      return 0;
    case WM_KILLFOCUS:
      focused_ = false;
      KillTimer(window_, kCaretTimer);
      view_.set_composition(L"");
      if (selecting_ || scrollbar_drag_ >= 0.0f) ReleaseCapture();
      frame();
      return 0;
    case WM_KEYDOWN: return key_down(wparam) ? 0 : DefWindowProcW(window_, message, wparam, lparam);
    case WM_CHAR: {
      const wchar_t c = static_cast<wchar_t>(wparam);
      // Control characters come from keys that are dealt with as keys.
      if (c < 0x20 || c == 0x7F) return 0;
      std::wstring text(1, c);
      // A character past the basic plane comes as a pair of UTF-16 units.
      if (c >= 0xD800 && c <= 0xDBFF) {
        pending_high_ = c;
        return 0;
      }
      if (c >= 0xDC00 && c <= 0xDFFF) {
        if (pending_high_ == 0) return 0;
        text.insert(text.begin(), pending_high_);
        pending_high_ = 0;
      }
      type_text(text);
      return 0;
    }
    case WM_DEADCHAR: return 0;
    // The text being composed is drawn with the rest; the candidates go under it.
    case WM_IME_SETCONTEXT: lparam &= ~ISC_SHOWUICOMPOSITIONWINDOW; break;
    case WM_IME_STARTCOMPOSITION: return 0;
    case WM_IME_COMPOSITION: composition_updated(lparam); return 0;
    case WM_IME_ENDCOMPOSITION:
      view_.set_composition(L"");
      frame();
      return 0;
    case WM_IME_CHAR:
      if (wparam >= 0x20 && wparam != 0x7F) type_text(std::wstring(1, static_cast<wchar_t>(wparam)));
      return 0;
    case WM_MOUSEMOVE: {
      const D2D1_POINT_2F point = mouse(lparam);
      mouse_moved(point.x, point.y);
      return 0;
    }
    case WM_LBUTTONDOWN: {
      const D2D1_POINT_2F point = mouse(lparam);
      mouse_pressed(point.x, point.y, (wparam & MK_SHIFT) != 0, false);
      return 0;
    }
    case WM_LBUTTONDBLCLK: {
      const D2D1_POINT_2F point = mouse(lparam);
      mouse_pressed(point.x, point.y, (wparam & MK_SHIFT) != 0, true);
      return 0;
    }
    case WM_LBUTTONUP:
      if (selecting_ || scrollbar_drag_ >= 0.0f) ReleaseCapture();
      return 0;
    case WM_CAPTURECHANGED:
      selecting_ = false;
      scrollbar_drag_ = -1.0f;
      frame();
      return 0;
    case WM_MOUSEWHEEL: wheel(GET_WHEEL_DELTA_WPARAM(wparam)); return 0;
    case WM_TIMER:
      if (wparam == kCaretTimer) {
        caret_on_ = !caret_on_;
        frame();
      } else if (wparam == kScrollTimer) {
        if (!view_.animate()) KillTimer(window_, kScrollTimer);
        frame();
      } else if (wparam == kStatusTimer) {
        KillTimer(window_, kStatusTimer);
        update_status();
        frame();
      } else if (wparam == kDriveTimer) {
        drive_step();
      }
      return 0;
    case WM_COMMAND: command(LOWORD(wparam)); return 0;
    case WM_DROPFILES: {
      const HDROP drop = reinterpret_cast<HDROP>(wparam);
      wchar_t path[MAX_PATH] = {};
      if (DragQueryFileW(drop, 0, path, MAX_PATH) > 0 && maybe_save()) load_file(path);
      DragFinish(drop);
      return 0;
    }
    case WM_CLOSE:
      if (maybe_save()) DestroyWindow(window_);
      return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_DPICHANGED: {
      gfx_.set_dpi(static_cast<float>(HIWORD(wparam)));
      const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
      SetWindowPos(window_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      layout();
      frame();
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(window_, message, wparam, lparam);
}

// ---------------------------------------------------------------------------
// Drawing

void App::layout() {
  RECT client = {};
  GetClientRect(window_, &client);
  const float scale = gfx_.scale();
  view_.set_bounds(client.right / scale, std::max(client.bottom / scale - status_height(), 0.0f));
  gfx_.resize(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom));
}

void App::frame() {
  if (window_) InvalidateRect(window_, nullptr, FALSE);
}

void App::render() {
  PAINTSTRUCT paint;
  BeginPaint(window_, &paint);
  ID2D1DeviceContext* dc = gfx_.begin_window();
  if (dc) {
    draw(dc);
    // A device that was lost is made again; the page keeps nothing of the old one.
    if (!gfx_.end_window() && gfx_.reset()) view_.forget_layouts();
  }
  EndPaint(window_, &paint);
}

void App::draw(ID2D1DeviceContext* dc) {
  // While an input method composes, the caret stays to be seen.
  view_.set_caret_visible(focused_ && (caret_on_ || !view_.composition().empty()));
  view_.draw(dc);
  draw_scrollbar(dc);
  draw_status(dc);
}

IWICBitmap* App::snapshot() {
  // A frame at a time brings the scroll where it is going; here they all pass at once.
  while (view_.animate()) {
  }
  IWICBitmap* bitmap = gfx_.begin_bitmap(view_.width(), view_.height());
  if (!bitmap) return nullptr;
  view_.set_caret_visible(true);
  view_.draw(gfx_.context());
  draw_status(gfx_.context());
  gfx_.end();
  return bitmap;  // the caller owns it
}

size_t App::caret_column() {
  const Row& row = model_.rows()[model_.caret_row()];
  if (!row.block) return 1;
  const Document& document = model_.document().parse();
  const size_t here = std::min(document.content_offset(*row.block, model_.caret()), row.block->content_length);
  const size_t line = std::min(document.content_offset(*row.block, TextPos(model_.caret().line, 0)), here);
  return 1 + here - line;
}

void App::draw_status(ID2D1DeviceContext* dc) {
  const float width = view_.width();
  const float top = view_.height();
  ID2D1SolidColorBrush* text = view_.brush(theme_.status_text);
  const float size = 12.0f;
  const float line = size * 1.35f;
  dc->FillRectangle(D2D1::RectF(0.0f, top, width, top + 1.0f), view_.brush(theme_.rule));
  dc->FillRectangle(D2D1::RectF(0.0f, top + 1.0f, width, top + status_height()), view_.brush(theme_.window));
  const float text_top = top + (status_height() - line) / 2.0f;
  const D2D1_RECT_F right = D2D1::RectF(width * 0.4f, text_top, width - theme_.page_padding * 0.5f, text_top + line);
  const std::wstring left = L"行 " + std::to_wstring(model_.caret_row() + 1) + L"，列 " + std::to_wstring(caret_column()) + L"    " +
                            std::to_wstring(words_) + L" 字";
  dc->DrawText(left.c_str(), static_cast<UINT32>(left.size()), view_.text_format(size, false),
               D2D1::RectF(theme_.page_padding * 0.5f, text_top, width * 0.6f, text_top + line), text, D2D1_DRAW_TEXT_OPTIONS_CLIP,
               DWRITE_MEASURING_MODE_NATURAL);
  dc->DrawText(status_right_.c_str(), static_cast<UINT32>(status_right_.size()), view_.text_format(size, true), right, text,
               D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}

D2D1_RECT_F App::scrollbar_thumb() {
  const float track = scroll_track();
  const float total = view_.max_scroll() + view_.height();
  const float thumb = std::min(std::max(track * view_.height() / std::max(total, 1.0f), kScrollbarLeastThumb), track);
  const float top = (track - thumb) * view_.scroll() / std::max(view_.max_scroll(), 1.0f);
  const float x = view_.width() - kScrollbarWidth;
  return D2D1::RectF(x + 2.0f, top, x + 2.0f + kScrollbarThumb, top + thumb);
}

void App::draw_scrollbar(ID2D1DeviceContext* dc) {
  if (view_.max_scroll() <= 0.0f) return;
  const bool held = scrollbar_drag_ >= 0.0f || scrollbar_hot_;
  dc->FillRoundedRectangle(D2D1::RoundedRect(scrollbar_thumb(), 3.0f, 3.0f), view_.brush(held ? theme_.scrollbar_hot : theme_.scrollbar));
}

// ---------------------------------------------------------------------------
// Input

bool App::key_down(WPARAM key) {
  // A scripted run says which modifier keys are down; otherwise the keyboard does.
  const bool shift = drive_ ? drive_shift_ : (GetKeyState(VK_SHIFT) & 0x8000) != 0;
  const bool control = drive_ ? drive_control_ : (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  return press_key(static_cast<UINT>(key), shift, control);
}

// A key the page deals with itself. False leaves it to the system, which is where
// the input method and the window manager get theirs.
bool App::press_key(UINT key, bool shift, bool control) {
  // While an input method composes, every key is its to make sense of.
  if (!view_.composition().empty()) return false;
  switch (key) {
    case VK_LEFT:
      control ? model_.move_word(false, shift) : model_.move_left(shift);
      moved(false);
      return true;
    case VK_RIGHT:
      control ? model_.move_word(true, shift) : model_.move_right(shift);
      moved(false);
      return true;
    case VK_UP: view_.move_vertical(-1, shift); moved(true); return true;
    case VK_DOWN: view_.move_vertical(1, shift); moved(true); return true;
    case VK_HOME:
      if (control) {
        model_.set_caret(TextPos());
      } else {
        model_.move_home(shift);
      }
      moved(false);
      return true;
    case VK_END:
      if (control) {
        model_.set_caret(TextPos(static_cast<size_t>(-1), static_cast<size_t>(-1)));
      } else {
        model_.move_end(shift);
      }
      moved(false);
      return true;
    case VK_PRIOR: view_.page(-1, shift); moved(true); return true;
    case VK_NEXT: view_.page(1, shift); moved(true); return true;
    case VK_BACK:
      control ? model_.delete_word(false) : model_.backspace();
      edited();
      return true;
    case VK_DELETE:
      control ? model_.delete_word(true) : model_.delete_forward();
      edited();
      return true;
    case VK_RETURN: model_.enter(); edited(); return true;
    case VK_TAB:
      if (control) return false;
      model_.tab(shift);
      edited();
      return true;
    case VK_ESCAPE:
      if (model_.has_selection()) {
        model_.set_caret(model_.caret());
        moved(false);
      }
      return true;
    default: break;
  }
  if (!control) return false;
  switch (key) {
    case 'A': model_.select_all(); moved(false); return true;
    case 'Z':
      shift ? model_.redo() : model_.undo();
      edited();
      return true;
    case 'Y': model_.redo(); edited(); return true;
    case 'X': copy(true); return true;
    case 'C': copy(false); return true;
    case 'V': paste(); return true;
    case 'S': shift ? save_as() : save(); return true;
    case 'O': open_file(); return true;
    case 'N': new_document(); return true;
    case 'B': surround("**", "**", 2, 2); return true;
    case 'I': surround("*", "*", 1, 1); return true;
    case 'D': surround("~~", "~~", 2, 2); return true;
    case 'K': surround("[", "](url)", 3, 6); return true;
    case 'E': export_html(); return true;
    case VK_OEM_PLUS:
    case VK_ADD: zoom(1.0f); return true;
    case VK_OEM_MINUS:
    case VK_SUBTRACT: zoom(-1.0f); return true;
    default: return false;
  }
}

void App::type_text(std::wstring_view text) {
  if (text.empty()) return;
  const std::u16string narrow(text.begin(), text.end());
  view_.set_composition(L"");
  model_.insert_text(utf16_to_utf8(narrow));
  edited();
}

void App::composition_updated(LPARAM flags) {
  // What the input method settled on is typed; what it is still working on is shown.
  if (flags & GCS_RESULTSTR) {
    const std::wstring result = composition_string(window_, GCS_RESULTSTR);
    if (!result.empty()) type_text(result);
  }
  view_.set_composition((flags & GCS_COMPSTR) ? composition_string(window_, GCS_COMPSTR) : std::wstring());
  place_candidates();
  edited();
}

// Tells the input method where its candidates belong: under the text being composed,
// clear of it.
void App::place_candidates() {
  const HIMC context = ImmGetContext(window_);
  if (!context) return;
  const float scale = gfx_.scale();
  const D2D1_RECT_F caret = view_.caret_box();
  POINT point = {static_cast<LONG>(caret.left * scale), static_cast<LONG>((caret.bottom - view_.scroll()) * scale)};
  COMPOSITIONFORM composition = {};
  composition.dwStyle = CFS_POINT;
  composition.ptCurrentPos = point;
  ImmSetCompositionWindow(context, &composition);
  CANDIDATEFORM candidate = {};
  candidate.dwStyle = CFS_EXCLUDE;
  candidate.ptCurrentPos = point;
  candidate.rcArea.left = static_cast<LONG>(caret.left * scale);
  candidate.rcArea.top = static_cast<LONG>((caret.top - view_.scroll()) * scale);
  candidate.rcArea.right = static_cast<LONG>(caret.right * scale);
  candidate.rcArea.bottom = static_cast<LONG>((caret.bottom - view_.scroll()) * scale);
  ImmSetCandidateWindow(context, &candidate);
  ImmReleaseContext(window_, context);
}

D2D1_POINT_2F App::mouse(LPARAM lparam) const {
  const float scale = gfx_.scale();
  return D2D1::Point2F(GET_X_LPARAM(lparam) / scale, GET_Y_LPARAM(lparam) / scale);
}

bool App::in_scrollbar(float x, float y) {
  return view_.max_scroll() > 0.0f && x >= view_.width() - kScrollbarWidth && y < view_.height();
}

void App::mouse_pressed(float x, float y, bool shift, bool twice) {
  if (y >= view_.height()) return;
  if (in_scrollbar(x, y)) {
    const D2D1_RECT_F thumb = scrollbar_thumb();
    scrollbar_drag_ = y >= thumb.top && y < thumb.bottom ? y - thumb.top : (thumb.bottom - thumb.top) / 2.0f;
    SetCapture(window_);
    mouse_moved(x, y);
    return;
  }
  // Clicks that come quickly, one at the same place as the last, count up: the second
  // takes a word, the third the row.
  const ULONGLONG now = GetTickCount64();
  const bool again = now - last_click_ < GetDoubleClickTime() &&
                     std::fabs(x - last_click_point_.x) < 8.0f && std::fabs(y - last_click_point_.y) < 8.0f;
  clicks_ = again ? clicks_ % 3 + 1 : 1;
  if (twice) clicks_ = std::max(clicks_, 2);
  last_click_ = now;
  last_click_point_ = D2D1::Point2F(x, y);
  view_.press(x, y, shift);
  if (clicks_ == 2) view_.select_word();
  if (clicks_ == 3) view_.select_row();
  selecting_ = true;
  SetCapture(window_);
  moved(false);
}

void App::mouse_moved(float x, float y) {
  if (scrollbar_drag_ >= 0.0f) {
    const D2D1_RECT_F thumb = scrollbar_thumb();
    const float travel = std::max(scroll_track() - (thumb.bottom - thumb.top), 1.0f);
    view_.scroll_to((y - scrollbar_drag_) / travel * view_.max_scroll());
    scrolled();
    return;
  }
  const bool hot = in_scrollbar(x, y);
  if (hot != scrollbar_hot_) {
    scrollbar_hot_ = hot;
    frame();
  }
  if (selecting_) {
    view_.drag(x, y);
    moved(true);
  }
}

void App::wheel(int delta) {
  // Three lines to a notch.
  const float lines = theme_.font_size * theme_.line_height * 3.0f * static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
  view_.scroll_to(view_.scroll_goal() - lines);
  scrolled();
}

// ---------------------------------------------------------------------------
// What changed

void App::scrolled() {
  if (window_) SetTimer(window_, kScrollTimer, 10, nullptr);
  frame();
}

void App::edited() {
  view_.reset_goal();
  view_.show_caret(typewriter_);
  words_stale_ = true;
  if (window_) SetTimer(window_, kStatusTimer, 400, nullptr);
  update_title();
  scrolled();
}

void App::moved(bool vertical) {
  if (!vertical) view_.reset_goal();
  view_.show_caret(typewriter_);
  caret_on_ = true;
  if (window_) SetTimer(window_, kCaretTimer, 530, nullptr);
  scrolled();
}

void App::update_status() {
  if (words_stale_) {
    words_ = count_words(model_.document().parse());
    words_stale_ = false;
  }
  const wchar_t* encoding = encoding_ == FileEncoding::Utf8       ? L"UTF-8"
                            : encoding_ == FileEncoding::Utf8Bom  ? L"UTF-8 BOM"
                            : encoding_ == FileEncoding::Utf16Le  ? L"UTF-16 LE"
                            : encoding_ == FileEncoding::Utf16Be  ? L"UTF-16 BE"
                                                                  : L"ANSI";
  const wchar_t* ending = model_.buffer().eol_style() == EolStyle::Lf ? L"LF" : model_.buffer().eol_style() == EolStyle::CrLf ? L"CRLF" : L"CR";
  status_right_ = std::wstring(encoding) + L"    " + ending;
  if (typewriter_) status_right_ += L"    打字机模式";
  if (focus_mode_) status_right_ += L"    专注模式";
}

}  // namespace zmora
