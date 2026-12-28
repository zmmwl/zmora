#pragma once

#include <string>

#include <windows.h>

#include "editor.h"
#include "editor_view.h"
#include "file_codec.h"
#include "gfx.h"
#include "theme.h"

struct IWICBitmap;

namespace zmora {

// What the window's timers are for.
constexpr UINT kCaretTimer = 1;
constexpr UINT kScrollTimer = 2;
constexpr UINT kStatusTimer = 3;
constexpr UINT kDriveTimer = 4;

// The application: a window with a document in it, and what can be done to it.
class App {
 public:
  App();
  ~App();
  // Shows a window and runs until it closes. `open` is a file to open, if there is one.
  int run(const std::wstring& open);
  // Works on a document without showing a window and tells whether what came of it is
  // what should. For development: `directory` receives screenshots and a report.
  int selftest(const std::wstring& directory);
  // Works on a document in a real window with what the keyboard and the mouse bring,
  // and tells whether what came of it is what should. For development: `directory`
  // receives the document, what was saved of it, and a report.
  int drive(const std::wstring& directory);

 private:
  enum Command {
    kNew = 1001,
    kOpen,
    kSave,
    kSaveAs,
    kExportHtml,
    kUndo,
    kRedo,
    kCut,
    kCopy,
    kPaste,
    kSelectAll,
    kBold,
    kItalic,
    kStrike,
    kCode,
    kLink,
    kThemeLight,
    kThemeDark,
    kTypewriter,
    kFocus,
    kZoomIn,
    kZoomOut,
    kAbout,
    kExit,
  };

  static LRESULT CALLBACK on_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam);

  void create_menu();
  // Fits the page to the window.
  void layout();
  void frame();
  void render();
  void draw(ID2D1DeviceContext* dc);
  void draw_status(ID2D1DeviceContext* dc);
  void draw_scrollbar(ID2D1DeviceContext* dc);
  float status_height() const { return 26.0f; }
  float scroll_track() const { return view_.height(); }
  D2D1_RECT_F scrollbar_thumb();
  size_t caret_column();
  // The page as it would be drawn now; the caller owns it.
  IWICBitmap* snapshot();

  // Input. `press_key` takes a virtual-key code with its modifiers.
  bool key_down(WPARAM key);
  bool press_key(UINT key, bool shift, bool control);
  void type_text(std::wstring_view text);
  void composition_updated(LPARAM flags);
  void place_candidates();
  void drive_step();
  void mouse_pressed(float x, float y, bool shift, bool twice);
  void mouse_moved(float x, float y);
  void wheel(int delta);
  bool in_scrollbar(float x, float y);
  D2D1_POINT_2F mouse(LPARAM lparam) const;

  // What changed: the text, or only where the caret is.
  void edited();
  void moved(bool vertical);
  void scrolled();
  void update_title();
  void update_status();

  // Commands.
  void command(UINT id);
  bool maybe_save();
  bool load_file(const std::wstring& path);
  bool save();
  bool save_as();
  void new_document();
  void open_file();
  void export_html();
  void copy(bool cut);
  void paste();
  void surround(const std::string& front, const std::string& back, size_t select_from, size_t select_to);
  void set_theme(const Theme& theme);
  void zoom(float delta);
  void check(UINT id, bool on);

  HINSTANCE instance_ = nullptr;
  HWND window_ = nullptr;
  bool focused_ = false;
  bool caret_on_ = true;
  bool selecting_ = false;
  ULONGLONG last_click_ = 0;
  int clicks_ = 0;
  D2D1_POINT_2F last_click_point_{0.0f, 0.0f};
  float scrollbar_drag_ = -1.0f;  // inside the thumb, where it is held; negative when it is not
  bool scrollbar_hot_ = false;
  wchar_t pending_high_ = 0;      // the first half of a character that takes two
  // Set while a scripted run works on the window, which says for itself whether Ctrl
  // and Shift are down.
  friend struct Drive;
  Drive* drive_ = nullptr;
  bool drive_control_ = false;
  bool drive_shift_ = false;
  std::wstring status_right_;

  std::wstring path_;
  FileEncoding encoding_ = FileEncoding::Utf8;
  Theme theme_;
  bool typewriter_ = false;
  bool focus_mode_ = false;
  size_t words_ = 0;
  bool words_stale_ = true;

  Graphics gfx_;
  EditorModel model_;
  EditorView view_;
};

}  // namespace zmora
