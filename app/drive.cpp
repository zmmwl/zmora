#include "app.h"

#include <cmath>
#include <cstdio>
#include <string_view>

namespace zmora {

namespace {

// Thirty paragraphs, more than a window holds. The run takes the second one away and
// types a paragraph at the end.
std::string paragraphs(int without) {
  std::string text;
  for (int i = 0; i < 30; ++i) {
    if (i == without) continue;
    if (!text.empty()) text += "\n\n";
    text += "\xE6\xAE\xB5\xE8\x90\xBD" + std::to_string(i);
  }
  return text;
}

const char* const kTyped = "\xE6\x96\xB0\xE5\xA2\x9E\xF0\x9F\x98\x80";
constexpr size_t kSteps = 17;
constexpr UINT kWheelUp = 240;

std::string place(TextPos pos) { return std::to_string(pos.line) + ":" + std::to_string(pos.col); }

std::string one_line(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (c == '\n') out += "\\n";
    else out += c;
  }
  return out;
}

bool about(float a, float b) { return std::fabs(a - b) < 0.5f; }

bool write_file(const std::wstring& path, std::string_view bytes) {
  FILE* file = _wfopen(path.c_str(), L"wb");
  if (!file) return false;
  const size_t written = std::fwrite(bytes.data(), 1, bytes.size(), file);
  std::fclose(file);
  return written == bytes.size();
}

bool read_file(const std::wstring& path, std::string& bytes) {
  FILE* file = _wfopen(path.c_str(), L"rb");
  if (!file) return false;
  char chunk[4096];
  for (;;) {
    const size_t got = std::fread(chunk, 1, sizeof(chunk), file);
    bytes.append(chunk, got);
    if (got < sizeof(chunk)) break;
  }
  std::fclose(file);
  return true;
}

}  // namespace

// A scripted run in a real window. What the keyboard and the mouse bring is put in the
// window's queue a step at a time, so that frames are drawn and the scroll moves
// between the steps as they would for whoever types. The messages of a step are handled
// once the step is over: each step says for itself which modifier keys are down, and
// what a step brought is looked at when the next one comes.
struct Drive {
  App& app;
  std::wstring directory;
  std::wstring source;
  std::wstring output;
  std::string text;     // the document as loaded
  std::string report;
  float goal = 0.0f;    // where the page is scrolled to once a paragraph is typed at the end
  size_t step = 0;
  int failures = 0;

  Drive(App& app, const std::wstring& directory)
      : app(app), directory(directory), source(directory + L"\\drive-in.md"), output(directory + L"\\drive-out.md"),
        text(paragraphs(-1)) {}

  void note(bool ok, const std::string& what) {
    report += ok ? "ok    " : "FAIL  ";
    report += what;
    report += '\n';
    if (!ok) ++failures;
  }

  int run() {
    CreateDirectoryW(directory.c_str(), nullptr);
    if (!write_file(source, text)) return 1;
    app.drive_ = this;
    const int code = app.run(source);
    app.drive_ = nullptr;
    if (code == 0 && step < kSteps + 1) {
      note(false, "the window was closed at step " + std::to_string(step) + " of " + std::to_string(kSteps));
    }
    report.insert(0, "display scale " + std::to_string(app.gfx_.scale()) + "\n");
    write_file(directory + L"\\drive-report.txt", report);
    return code != 0 ? code : failures != 0 ? 1 : 0;
  }

  void check(size_t at) {
    const EditorModel& model = app.model_;
    const std::string shown(model.buffer().text());
    const std::string caret = place(model.caret());
    const std::string anchor = place(model.anchor());
    const std::string joined = paragraphs(1);
    const std::string all = joined + "\n\n" + kTyped;
    bool ok = false;
    const char* what = "";
    switch (at) {
      case 0:
        what = "what Tab, Enter, Backspace and Escape bring besides the key, and half a character, is not text";
        ok = shown == text && caret == "0:0";
        break;
      case 1: what = "a click right of the first row puts the caret at its end"; ok = caret == "0:7" && anchor == caret; break;
      case 2: what = "a character goes in where the caret is"; ok = shown == std::string(text).insert(7, "X") && caret == "0:8"; break;
      case 3: what = "Ctrl+Z takes it back"; ok = shown == text && caret == "0:7"; break;
      case 4: what = "Shift+Down selects to the end of the row below"; ok = anchor == "0:7" && caret == "2:7"; break;
      case 5: what = "Backspace takes what was selected"; ok = shown == joined && caret == "0:7"; break;
      case 6: {
        what = "Ctrl+End puts the caret at the end of the text, and the page scrolls to show it";
        const float settled = app.view_.scroll_goal();
        const D2D1_RECT_F box = app.view_.caret_box();
        ok = caret == "56:8" && box.top >= settled - 0.5f && box.bottom <= settled + app.view_.height() + 0.5f;
        break;
      }
      case 7: what = "Enter at the end breaks the line once"; ok = shown == joined + "\n" && caret == "57:0"; break;
      case 8:
        what = "typing makes a paragraph, with the character that came in two halves";
        goal = app.view_.scroll_goal();
        ok = shown == all && caret == "58:10";
        break;
      case 9:
        what = "the wheel scrolls the page";
        ok = about(app.view_.scroll_goal(), std::max(goal - kWheelUp / 120.0f * 3.0f * app.theme_.font_size * app.theme_.line_height, 0.0f));
        break;
      case 10: {
        what = "a window made over lays the page out to fit";
        RECT client = {};
        GetClientRect(app.window_, &client);
        const float scale = app.gfx_.scale();
        ok = about(app.view_.width() * scale, static_cast<float>(client.right)) &&
             about((app.view_.height() + app.status_height()) * scale, static_cast<float>(client.bottom));
        break;
      }
      case 11: what = "Ctrl+Home puts the caret at the start, and the scroll turns back"; ok = caret == "0:0" && app.view_.scroll_goal() == 0.0f; break;
      case 12:
      case 13: return;
      case 14: what = "the scroll gets where it was going"; ok = app.view_.scroll() < 0.5f; break;
      case 15:
        what = "a double click takes a word";
        ok = model.has_selection() && model.anchor().line == 0 && model.caret().line == 0 && shown == all;
        break;
      case 16: what = "Escape drops the selection"; ok = !model.has_selection() && shown == all; break;
      default: return;
    }
    note(ok, "step " + std::to_string(at) + ": " + what +
                 (ok ? "" : "  (caret " + caret + (anchor == caret ? "" : " anchor " + anchor) +
                              ", scroll " + std::to_string(static_cast<int>(app.view_.scroll())) + ", text " + one_line(shown) + ")"));
  }

  void tick() {
    if (step > 0) check(step - 1);
    const float scale = app.gfx_.scale();
    const LPARAM row = static_cast<LPARAM>(static_cast<WORD>((app.theme_.page_padding + 12.0f) * scale));
    const auto key = [&](UINT code) { PostMessageW(app.window_, WM_KEYDOWN, code, 0); };
    const auto type = [&](std::wstring_view chars) {
      for (const wchar_t c : chars) PostMessageW(app.window_, WM_CHAR, c, 0);
    };
    const auto click = [&](float x, bool twice) {
      const LPARAM at = MAKELONG(static_cast<WORD>(x * scale), static_cast<WORD>(row));
      PostMessageW(app.window_, WM_MOUSEMOVE, 0, at);
      PostMessageW(app.window_, WM_LBUTTONDOWN, MK_LBUTTON, at);
      PostMessageW(app.window_, WM_LBUTTONUP, 0, at);
      if (!twice) return;
      PostMessageW(app.window_, WM_LBUTTONDBLCLK, MK_LBUTTON, at);
      PostMessageW(app.window_, WM_LBUTTONUP, 0, at);
    };
    switch (step++) {
      case 0: type(std::wstring(L"\t\r\b") + wchar_t{0x1B} + wchar_t{0xDC00}); break;
      case 1: app.drive_control_ = false; app.drive_shift_ = false; click(300.0f, false); break;
      case 2: type(L"X"); break;
      case 3: app.drive_control_ = true; key('Z'); break;
      case 4: app.drive_control_ = false; app.drive_shift_ = true; key(VK_DOWN); break;
      case 5: app.drive_shift_ = false; key(VK_BACK); break;
      case 6: app.drive_control_ = true; key(VK_END); break;
      case 7: app.drive_control_ = false; key(VK_RETURN); break;
      case 8: type(std::wstring(L"\u65B0\u589E") + wchar_t{0xD83D} + wchar_t{0xDE00}); break;
      case 9: PostMessageW(app.window_, WM_MOUSEWHEEL, static_cast<WPARAM>(kWheelUp) << 16, 0); break;
      case 10: SetWindowPos(app.window_, nullptr, 0, 0, 760, 560, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); break;
      case 11: app.drive_control_ = true; key(VK_HOME); break;
      case 12:
      case 13:
      case 14: break;  // the scroll finds where it is going
      case 15: app.drive_control_ = false; click(36.0f, true); break;
      case 16: key(VK_ESCAPE); break;
      default:
        KillTimer(app.window_, kDriveTimer);
        app.path_ = output;
        app.encoding_ = FileEncoding::Utf8;
        app.save();
        std::string saved;
        note(read_file(output, saved) && saved == app.model_.buffer().text(), "the file on disk holds what the window shows");
        DestroyWindow(app.window_);
        return;
    }
  }
};

void App::drive_step() { drive_->tick(); }

int App::drive(const std::wstring& directory) {
  Drive script(*this, directory);
  return script.run();
}

}  // namespace zmora
