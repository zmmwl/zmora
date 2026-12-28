#include "app.h"

#include <algorithm>
#include <commdlg.h>
#include <cstring>

#include "md_parser.h"
#include "utf8.h"

namespace zmora {

namespace {

constexpr wchar_t kMarkdownFilter[] = L"Markdown 文件 (*.md;*.markdown;*.mmd;*.txt)\0*.md;*.markdown;*.mmd;*.txt\0所有文件 (*.*)\0*.*\0\0";
constexpr wchar_t kHtmlFilter[] = L"网页 (*.html;*.htm)\0*.html;*.htm\0\0";
constexpr uint64_t kMostBytes = 512ull * 1024 * 1024;  // more than any text a person writes

// What the exported page looks like, until themes are more than a choice of two.
constexpr char kHtmlStyle[] = R"(
body { margin: 0; color: #24292f; background: #fff; font: 16px/1.6 "Segoe UI", "Microsoft YaHei", sans-serif; }
article { max-width: 900px; margin: 0 auto; padding: 40px 40px 100px; }
h1, h2 { padding-bottom: .3em; border-bottom: 1px solid #d0d7de; }
h1 { font-size: 2.25em; } h2 { font-size: 1.75em; } h3 { font-size: 1.5em; } h4 { font-size: 1.25em; }
h6 { font-size: 1em; color: #57606a; }
a { color: #4183c4; text-decoration: none; } a:hover { text-decoration: underline; }
code, pre { font-family: Consolas, "Courier New", monospace; font-size: .9em; }
code { padding: .15em .35em; border-radius: 3px; background: rgba(175, 184, 193, .2); }
pre { padding: 16px; overflow: auto; border: 1px solid #d0d7de; border-radius: 6px; background: #f6f8fa; line-height: 1.5; }
pre code { padding: 0; background: none; }
blockquote { margin: .8em 0; padding: 0 1em; border-left: 4px solid #d0d7de; color: #57606a; }
table { border-collapse: collapse; } th, td { padding: 6px 13px; border: 1px solid #d0d7de; } th { background: #f6f8fa; }
hr { margin: 24px 0; border: 0; border-top: 1px solid #d0d7de; }
img { max-width: 100%; }
)";

std::wstring utf8_to_wide(std::string_view utf8) {
  const std::u16string narrow = utf8_to_utf16(utf8);
  return std::wstring(narrow.begin(), narrow.end());
}

std::string wide_to_utf8(const std::wstring& wide) {
  return utf16_to_utf8(std::u16string_view(reinterpret_cast<const char16_t*>(wide.data()), wide.size()));
}

// Windows reads files that are not UTF-8 in the code page of the system.
const SystemCodec kSystemDecoder = [](std::string_view bytes) {
  if (bytes.empty()) return std::string();
  const int length = MultiByteToWideChar(CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
  std::wstring wide(length > 0 ? static_cast<size_t>(length) : 0u, L'\0');
  if (!wide.empty()) MultiByteToWideChar(CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), wide.data(), length);
  return wide_to_utf8(wide);
};

const SystemCodec kSystemEncoder = [](std::string_view utf8) {
  const std::wstring wide = utf8_to_wide(utf8);
  if (wide.empty()) return std::string();
  BOOL substitute = FALSE;
  const int length = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, &substitute);
  std::string bytes(length > 0 ? static_cast<size_t>(length) : 0u, '\0');
  if (!bytes.empty()) {
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), bytes.data(), length, nullptr, &substitute);
  }
  return bytes;
};

bool read_bytes(const std::wstring& path, std::string& bytes) {
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size = {};
  std::string out;
  bool ok = GetFileSizeEx(file, &size) != 0 && size.QuadPart >= 0 && static_cast<uint64_t>(size.QuadPart) <= kMostBytes;
  if (ok) {
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    ok = out.empty() || (ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) != 0 && read == out.size());
  }
  CloseHandle(file);
  bytes = std::move(out);
  return ok;
}

// Written whole or not at all: what is on the disk stays until the new text is.
bool write_bytes(const std::wstring& path, std::string_view bytes) {
  const std::wstring temporary = path + L".zmora-tmp";
  const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  bool ok = bytes.empty() || (WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) != 0 && written == bytes.size());
  if (ok) ok = FlushFileBuffers(file) != 0;
  CloseHandle(file);
  if (!ok || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temporary.c_str());
    return false;
  }
  return true;
}

std::wstring file_name(const std::wstring& path) {
  const size_t slash = path.find_last_of(L"\\/:");
  return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::string html_escape(std::string_view text) {
  std::string out;
  for (const char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

// A file to open, or to save to; empty when the choice was not to.
std::wstring ask_file(HWND window, bool saving, const wchar_t* filter, const wchar_t* extension, const std::wstring& name) {
  wchar_t chosen[MAX_PATH] = {};
  wcsncpy_s(chosen, name.c_str(), _TRUNCATE);
  OPENFILENAMEW dialog = {};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = window;
  dialog.lpstrFilter = filter;
  dialog.lpstrFile = chosen;
  dialog.nMaxFile = MAX_PATH;
  dialog.lpstrDefExt = extension;
  dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (saving ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
  const BOOL chosen_ok = saving ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
  return chosen_ok ? std::wstring(chosen) : std::wstring();
}

void report(HWND window, const wchar_t* what, const std::wstring& path) {
  MessageBoxW(window, (std::wstring(what) + L"\n" + path).c_str(), L"zmora", MB_OK | MB_ICONERROR);
}

}  // namespace

void App::check(UINT id, bool on) {
  CheckMenuItem(GetMenu(window_), id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
}

void App::create_menu() {
  HMENU bar = CreateMenu();
  const auto popup = [&](HMENU menu, const wchar_t* title) {
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(menu), title);
  };
  const auto item = [&](HMENU menu, UINT id, const wchar_t* label) { AppendMenuW(menu, MF_STRING, id, label); };
  const auto split = [](HMENU menu) { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); };

  HMENU file = CreatePopupMenu();
  item(file, kNew, L"新建(&N)\tCtrl+N");
  item(file, kOpen, L"打开(&O)…\tCtrl+O");
  split(file);
  item(file, kSave, L"保存(&S)\tCtrl+S");
  item(file, kSaveAs, L"另存为(&A)…");
  split(file);
  item(file, kExportHtml, L"导出网页(&E)…\tCtrl+E");
  split(file);
  item(file, kExit, L"退出(&X)");
  popup(file, L"文件(&F)");

  HMENU edit = CreatePopupMenu();
  item(edit, kUndo, L"撤销(&U)\tCtrl+Z");
  item(edit, kRedo, L"重做(&R)\tCtrl+Y");
  split(edit);
  item(edit, kCut, L"剪切(&T)\tCtrl+X");
  item(edit, kCopy, L"复制(&C)\tCtrl+C");
  item(edit, kPaste, L"粘贴(&P)\tCtrl+V");
  split(edit);
  item(edit, kSelectAll, L"全选(&A)\tCtrl+A");
  popup(edit, L"编辑(&E)");

  HMENU format = CreatePopupMenu();
  item(format, kBold, L"加粗(&B)\tCtrl+B");
  item(format, kItalic, L"斜体(&I)\tCtrl+I");
  item(format, kStrike, L"删除线(&D)\tCtrl+D");
  item(format, kLink, L"链接(&K)…\tCtrl+K");
  popup(format, L"格式(&O)");

  HMENU view = CreatePopupMenu();
  item(view, kThemeLight, L"浅色主题(&L)");
  item(view, kThemeDark, L"深色主题(&D)");
  split(view);
  item(view, kTypewriter, L"打字机模式(&T)");
  item(view, kFocus, L"专注模式(&F)");
  split(view);
  item(view, kZoomIn, L"放大(&+)\tCtrl+=");
  item(view, kZoomOut, L"缩小(&-)\tCtrl+-");
  popup(view, L"视图(&V)");

  HMENU help = CreatePopupMenu();
  item(help, kAbout, L"关于 zmora(&A)…");
  popup(help, L"帮助(&H)");

  SetMenu(window_, bar);
  check(kThemeLight, !theme_.dark);
  check(kThemeDark, theme_.dark);
}

void App::command(UINT id) {
  switch (id) {
    case kNew: new_document(); break;
    case kOpen: open_file(); break;
    case kSave: save(); break;
    case kSaveAs: save_as(); break;
    case kExportHtml: export_html(); break;
    case kExit: SendMessageW(window_, WM_CLOSE, 0, 0); break;
    case kUndo: model_.undo(); edited(); break;
    case kRedo: model_.redo(); edited(); break;
    case kCut: copy(true); break;
    case kCopy: copy(false); break;
    case kPaste: paste(); break;
    case kSelectAll: model_.select_all(); moved(false); break;
    case kBold: surround("**", "**", 2, 2); break;
    case kItalic: surround("*", "*", 1, 1); break;
    case kStrike: surround("~~", "~~", 2, 2); break;
    case kLink: surround("[", "](url)", 3, 6); break;
    case kThemeLight: set_theme(light_theme()); break;
    case kThemeDark: set_theme(dark_theme()); break;
    case kTypewriter:
      typewriter_ = !typewriter_;
      check(kTypewriter, typewriter_);
      update_status();
      if (typewriter_) {
        view_.show_caret(true);
        scrolled();
      }
      frame();
      break;
    case kFocus:
      focus_mode_ = !focus_mode_;
      view_.set_focus_mode(focus_mode_);
      check(kFocus, focus_mode_);
      update_status();
      frame();
      break;
    case kZoomIn: zoom(1.0f); break;
    case kZoomOut: zoom(-1.0f); break;
    case kAbout:
      MessageBoxW(window_, L"zmora 0.1\n\n原生 C++ 写成的 Markdown 编辑器。", L"关于 zmora", MB_OK | MB_ICONINFORMATION);
      break;
    default: break;
  }
}

void App::set_theme(const Theme& theme) {
  theme_ = theme;
  view_.set_theme(theme_);
  check(kThemeLight, !theme_.dark);
  check(kThemeDark, theme_.dark);
  frame();
}

void App::zoom(float delta) {
  Theme theme = theme_;
  theme.font_size = std::min(std::max(theme.font_size + delta, 10.0f), 30.0f);
  set_theme(theme);
  view_.show_caret(typewriter_);
  scrolled();
}

void App::update_title() {
  const std::wstring name = path_.empty() ? std::wstring(L"未命名") : file_name(path_);
  SetWindowTextW(window_, (name + (model_.modified() ? L" ●" : L"") + L" - zmora").c_str());
}

bool App::load_file(const std::wstring& path) {
  std::string bytes;
  if (!read_bytes(path, bytes)) {
    report(window_, L"无法读取文件：", path);
    return false;
  }
  const FileText file = decode_file(bytes, kSystemDecoder);
  model_.load(file.text);
  path_ = path;
  encoding_ = file.encoding;
  view_.set_composition(L"");
  view_.scroll_to(0.0f);
  words_stale_ = true;
  update_title();
  update_status();
  frame();
  return true;
}

bool App::save() {
  if (path_.empty()) return save_as();
  if (!write_bytes(path_, encode_file(model_.buffer().text(), encoding_, kSystemEncoder))) {
    report(window_, L"无法写入文件：", path_);
    return false;
  }
  model_.mark_saved();
  update_title();
  frame();
  return true;
}

bool App::save_as() {
  const std::wstring path = ask_file(window_, true, kMarkdownFilter, L"md", path_.empty() ? std::wstring(L"未命名.md") : path_);
  if (path.empty()) return false;
  path_ = path;
  return save();
}

// Before a document goes, the one that is there gets the chance to be saved.
bool App::maybe_save() {
  if (!model_.modified()) return true;
  const std::wstring name = path_.empty() ? std::wstring(L"未命名的文档") : file_name(path_);
  const int answer = MessageBoxW(window_, (L"是否保存对 " + name + L" 的更改？").c_str(), L"zmora", MB_YESNOCANCEL | MB_ICONQUESTION);
  if (answer == IDCANCEL) return false;
  return answer != IDYES || save();
}

void App::new_document() {
  if (!maybe_save()) return;
  model_.load("");
  path_.clear();
  encoding_ = FileEncoding::Utf8;
  view_.set_composition(L"");
  view_.scroll_to(0.0f);
  words_stale_ = true;
  update_title();
  update_status();
  frame();
}

void App::open_file() {
  if (!maybe_save()) return;
  const std::wstring path = ask_file(window_, false, kMarkdownFilter, L"md", L"");
  if (!path.empty()) load_file(path);
}

void App::export_html() {
  std::wstring name = L"未命名";
  if (!path_.empty()) {
    name = file_name(path_);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) name.resize(dot);
  }
  const std::wstring path = ask_file(window_, true, kHtmlFilter, L"html", name + L".html");
  if (path.empty()) return;
  const std::string html = std::string("<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n<meta charset=\"utf-8\">\n<title>") +
                           html_escape(wide_to_utf8(name)) + "</title>\n<style>" + kHtmlStyle + "</style>\n</head>\n<body>\n" +
                           "<article class=\"markdown-body\">\n" + render_html(model_.document().parse()) + "</article>\n</body>\n</html>\n";
  if (!write_bytes(path, html)) report(window_, L"无法写入文件：", path);
}

void App::copy(bool cut) {
  if (!model_.has_selection()) return;
  const std::wstring text = utf8_to_wide(model_.buffer().substring(std::min(model_.anchor(), model_.caret()), std::max(model_.anchor(), model_.caret())));
  if (OpenClipboard(window_)) {
    EmptyClipboard();
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    if (memory) {
      memcpy(GlobalLock(memory), text.c_str(), (text.size() + 1) * sizeof(wchar_t));
      GlobalUnlock(memory);
      // The clipboard owns the memory from here; when it would not take it, it is given back.
      if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
  }
  if (cut) {
    model_.backspace();
    edited();
  }
}

void App::paste() {
  std::wstring text;
  if (OpenClipboard(window_)) {
    const HANDLE memory = GetClipboardData(CF_UNICODETEXT);
    if (memory) {
      const wchar_t* chars = static_cast<const wchar_t*>(GlobalLock(memory));
      if (chars) {
        text = chars;
        GlobalUnlock(memory);
      }
    }
    CloseClipboard();
  }
  type_text(text);
}

// What is selected, or nothing, is put between `front` and `back`. What lies from
// `select_from` to `select_to` in the result is selected afterwards; with nothing
// selected before, that is where the caret is to type into.
void App::surround(const std::string& front, const std::string& back, size_t select_from, size_t select_to) {
  const TextPos from = std::min(model_.anchor(), model_.caret());
  const std::string selected = model_.has_selection() ? model_.buffer().substring(from, std::max(model_.anchor(), model_.caret())) : std::string();
  const std::string all = front + selected + back;
  const TextPos begin = TextBuffer::advance(from, all.substr(0, select_from));
  const TextPos end = TextBuffer::advance(from, all.substr(0, select_to));
  model_.insert_text(all);
  // Into it first, so that it shows the syntax it is made of; then the rest can be picked in it.
  model_.set_caret(begin);
  if (begin != end) model_.set_selection(begin, end);
  edited();
}

}  // namespace zmora
