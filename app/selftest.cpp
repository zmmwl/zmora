#include <fstream>

#include <wincodec.h>

#include "app.h"
#include "md_parser.h"
#include "utf8.h"

namespace zmora {

namespace {

const char* const kSample = R"md(---
title: 示例文档
---

# zmora 使用说明

zmora 是一款用 **C++** 写成的 Markdown 编辑器，追求*极致*的体验。

## 文本样式

支持 ==高亮==、`行内代码`、~~删除线~~，以及链接 [zmora](https://example.com) 和 <https://example.org>。

行内公式 $E = mc^2$，以及一张图片 ![替代文字](images/pic.png)。

> 这是一段引用。
> 引用可以有第二行。
>
> 引用的第二段。

## 列表

- 第一项，带 **粗体**
- 第二项
  - 嵌套项
- 第三项

1. 有序一
2. 有序二

## 代码

```cpp
int main() {
    return 0;
}
```

| 左对齐 | 右对齐 | 居中 |
| :--- | ---: | :---: |
| a | b | c |
| **粗** | `码` | [链](/u) |

---

脚注引用[^1]。

[^1]: 这是脚注。

最后一段。)md";

// The bitmap as a PNG file. S_OK, or else the step that did not work is in `step`.
HRESULT write_png(IWICBitmap* bitmap, const std::wstring& path, int& step) {
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  ComPtr<IPropertyBag2> options;
  HRESULT hr = S_OK;
  step = 1;
  if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()));
  step = 2;
  if (SUCCEEDED(hr)) hr = factory->CreateStream(stream.GetAddressOf());
  step = 3;
  if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  step = 4;
  if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf());
  step = 5;
  if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  step = 6;
  if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf());
  step = 7;
  if (SUCCEEDED(hr)) hr = frame->Initialize(options.Get());
  step = 8;
  if (SUCCEEDED(hr)) hr = frame->WriteSource(bitmap, nullptr);
  step = 9;
  if (SUCCEEDED(hr)) hr = frame->Commit();
  step = 10;
  if (SUCCEEDED(hr)) hr = encoder->Commit();
  return hr;
}

bool write_text(const std::wstring& path, const std::string& text) {
  std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
  out << text;
  return out.good();
}

bool read_text(const std::wstring& path, std::string& text) {
  std::ifstream in(path.c_str(), std::ios::binary);
  text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return in.good() || !text.empty();
}

std::string to_utf8(const std::wstring& wide) {
  const std::u16string narrow(wide.begin(), wide.end());
  return utf16_to_utf8(narrow);
}

std::wstring to_wide(std::string_view utf8) {
  const std::u16string narrow = utf8_to_utf16(utf8);
  return std::wstring(narrow.begin(), narrow.end());
}

bool ends_with(std::string_view text, std::string_view tail) {
  return text.size() >= tail.size() && text.substr(text.size() - tail.size()) == tail;
}

std::wstring last_line(const TextBuffer& buffer) { return to_wide(buffer.line(buffer.line_count() - 1)); }

// Whether the pixel at `x`, `y` of the bitmap is nearer `one` color than `other`.
bool pixel_is(IWICBitmap* bitmap, int x, int y, D2D1_COLOR_F one, D2D1_COLOR_F other) {
  ComPtr<IWICBitmapLock> lock;
  if (FAILED(bitmap->Lock(nullptr, WICBitmapLockRead, lock.GetAddressOf()))) return false;
  UINT size = 0;
  UINT stride = 0;
  WICInProcPointer bytes = nullptr;
  lock->GetStride(&stride);
  lock->GetDataPointer(&size, &bytes);
  if (!bytes || static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4 + 4 > size) return false;
  const BYTE* pixel = bytes + static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4;
  const float red = pixel[2] / 255.0f, green = pixel[1] / 255.0f, blue = pixel[0] / 255.0f;
  const auto distance = [&](D2D1_COLOR_F color) {
    const float r = red - color.r, g = green - color.g, b = blue - color.b;
    return r * r + g * g + b * b;
  };
  return distance(one) < distance(other);
}

}  // namespace

int App::selftest(const std::wstring& directory) {
  CreateDirectoryW(directory.c_str(), nullptr);
  if (!gfx_.init(nullptr)) return 2;
  gfx_.set_dpi(96.0f);
  view_.set_theme(theme_);
  view_.set_bounds(1100.0f, 800.0f);
  focused_ = true;
  model_.load(kSample);
  words_stale_ = true;
  update_status();

  int failures = 0;
  std::string report;
  const auto check = [&](bool ok, const std::string& what) {
    report += ok ? "ok    " : "FAIL  ";
    report += what;
    report += "\n";
    if (!ok) ++failures;
  };
  const auto shot = [&](const wchar_t* name) {
    const ComPtr<IWICBitmap> bitmap(snapshot());
    int step = 0;
    const HRESULT written = bitmap ? write_png(bitmap.Get(), directory + L"\\" + name, step) : gfx_.error();
    const bool ok = SUCCEEDED(written);
    report += ok ? "ok    " : "FAIL  ";
    report += "screenshot " + to_utf8(name) +
              (ok ? "" : " failed: " + std::to_string(static_cast<unsigned long>(written)) + " at step " + std::to_string(step) + " end " +
                         std::to_string(static_cast<unsigned long>(gfx_.error()))) +
              "\n";
    if (!ok) ++failures;
  };
  const auto text = [&] { return std::string(model_.buffer().text()); };

  shot(L"01-page.png");
  check(words_ > 20, "words are counted: " + std::to_string(words_));

  // To the end, a paragraph more, typed.
  press_key(VK_END, false, true);
  const TextPos end(model_.buffer().line_count() - 1, model_.buffer().line(model_.buffer().line_count() - 1).size());
  check(model_.caret() == end, "Ctrl+End puts the caret at the end of the text");
  press_key(VK_RETURN, false, false);
  check(text().size() == std::string(kSample).size() + 1, "Enter at the end of the text breaks the line once");
  type_text(L"新增一段**加粗**文字");
  check(ends_with(text(), "最后一段。\n\n新增一段**加粗**文字"), "typing makes a paragraph of its own");
  const TextPos typed(model_.caret());
  check(typed.col == std::string("新增一段**加粗**文字").size(), "a Chinese character takes three bytes: caret column " + std::to_string(typed.col));
  shot(L"02-typed.png");

  // Left steps over the closing marker and into the emphasis, which shows its syntax.
  press_key(VK_LEFT, false, false);
  press_key(VK_LEFT, false, false);
  check(model_.active_view().text == "新增一段加粗文字", "outside the emphasis it stays rendered");
  press_key(VK_LEFT, false, false);
  check(model_.active_view().text.find("**") != std::string::npos && model_.active_view().concealed.empty(), "inside it its syntax shows");
  shot(L"03-reveal.png");

  press_key(VK_HOME, true, false);
  check(model_.has_selection() && model_.caret().col == 0 && model_.anchor().col == std::string("新增一段**加粗").size(),
        "Shift+Home selects from the caret to the start of the row");
  shot(L"04-selection.png");
  press_key(VK_BACK, false, false);
  check(last_line(model_.buffer()) == L"**文字", "Backspace deletes what was selected");
  press_key('Z', false, true);
  check(last_line(model_.buffer()) == L"新增一段**加粗**文字", "Ctrl+Z brings it back");

  // A click on the page puts the caret where it landed.
  view_.scroll_to(0.0f);
  while (view_.animate()) {
  }
  mouse_pressed(200.0f, 60.0f, false, false);
  check(model_.caret_row() <= 1, "a click near the top puts the caret in the first row: " + std::to_string(model_.caret_row()));
  press_key(VK_DOWN, false, false);
  const size_t below = model_.caret_row();
  check(below >= 1 && below <= 3, "Down moves to the row below: " + std::to_string(below));
  shot(L"05-caret-top.png");

  // Tab indents a list item.
  size_t item = 0;
  for (size_t i = 0; i < model_.rows().size(); ++i) {
    if (model_.rows()[i].block && model_.document().parse().content(*model_.rows()[i].block).rfind("第三项", 0) == 0) item = i;
  }
  model_.set_caret(model_.row_start(item));
  press_key(VK_TAB, false, false);
  check(text().find("\n  - 第三项\n") != std::string::npos, "Tab indents a list item");
  shot(L"06-indented.png");

  // Looks.
  set_theme(dark_theme());
  shot(L"07-dark.png");
  view_.set_focus_mode(true);
  shot(L"08-focus.png");
  view_.set_focus_mode(false);
  zoom(2.0f);
  check(theme_.font_size == 18.0f, "zoom changes the size of the type");
  shot(L"09-zoomed.png");
  zoom(-2.0f);
  set_theme(light_theme());
  view_.set_bounds(620.0f, 800.0f);
  shot(L"10-narrow.png");
  view_.set_bounds(1100.0f, 800.0f);

  const std::string html = render_html(model_.document().parse());
  check(write_text(directory + L"\\export.html", html) && html.find("<h1") != std::string::npos, "the document is exported as HTML");

  // A document typed from nothing, as a first-time user would.
  model_.load("");
  type_text(L"# 我的笔记");
  press_key(VK_RETURN, false, false);
  type_text(L"第一行");
  press_key(VK_RETURN, false, false);
  type_text(L"- 事项");
  press_key(VK_RETURN, false, false);
  type_text(L"第二项");
  check(text() == "# 我的笔记\n\n第一行\n\n- 事项\n- 第二项", "a document typed from nothing:\n" + text());
  shot(L"11-new.png");

  // Saving, and opening again: nothing is lost on the way.
  path_ = directory + L"\\roundtrip.md";
  encoding_ = FileEncoding::Utf8;
  check(save(), "the document is saved");
  const std::string saved = text();
  model_.load("changed");
  check(load_file(path_) && text() == saved, "and opens again as it was");
  path_.clear();

  // Pages longer than the window. Rows are measured as they are drawn, and only those
  // that come into view are; the rest are estimated. The estimate is right for short
  // paragraphs and half as large again for long Chinese ones.
  const auto long_document = [](size_t characters) {
    std::string line;
    for (size_t n = 0; n < characters; ++n) line += "\xE4\xB8\xAD";
    std::string text;
    for (int i = 0; i < 40; ++i) {
      if (i) text += "\n\n";
      text += "\xE6\xAE\xB5\xE8\x90\xBD" + std::to_string(i) + line;
    }
    return text;
  };
  const auto in_view = [&] {
    const D2D1_RECT_F caret = view_.caret_box();
    return view_.scroll() > 0.0f && view_.scroll() <= view_.max_scroll() + 0.5f && caret.top - view_.scroll() >= -0.5f &&
           caret.bottom - view_.scroll() <= view_.height() + 0.5f;
  };
  model_.load(long_document(70));
  press_key(VK_NEXT, false, false);
  check(model_.caret().line == 22, "PageDown from the top puts the caret a page down, measured: line " + std::to_string(model_.caret().line));
  press_key(VK_PRIOR, false, false);
  check(model_.caret().line == 0 && view_.scroll() == 0.0f, "PageUp brings the caret and the page back to the start: line " +
                                                             std::to_string(model_.caret().line) + ", scroll " + std::to_string(static_cast<int>(view_.scroll())));
  for (const size_t characters : {0u, 70u}) {
    const std::string what = characters ? "long paragraphs" : "short paragraphs";
    model_.load(long_document(characters));
    press_key(VK_END, false, true);
    check(model_.caret().line == 78, "Ctrl+End goes to the end: " + what);
    shot(characters ? L"12-end-long.png" : L"12-end-short.png");
    check(in_view(), "the page is scrolled to its end and no further, with the caret in view: " + what + " (scroll " +
                         std::to_string(static_cast<int>(view_.scroll())) + " of " + std::to_string(static_cast<int>(view_.max_scroll())) + ")");
    const ComPtr<IWICBitmap> bitmap(snapshot());
    const D2D1_RECT_F caret = view_.caret_box();
    check(bitmap && pixel_is(bitmap.Get(), static_cast<int>(caret.left + 0.5f), static_cast<int>((caret.top + caret.bottom) * 0.5f - view_.scroll()),
                              theme_.caret, theme_.page),
          "the caret is drawn where the text ends: " + what);
  }

  // Made narrower, the text wraps otherwise and every row is laid out again. What was
  // in view stays in view: the caret when the page was scrolled for it, and otherwise the
  // row at the top.
  view_.set_bounds(560.0f, 800.0f);
  shot(L"13-narrower.png");
  check(in_view(), "made narrower with the caret in view, the caret stays in view: scroll " + std::to_string(static_cast<int>(view_.scroll())) + " of " +
                       std::to_string(static_cast<int>(view_.max_scroll())));
  view_.set_bounds(1100.0f, 800.0f);
  view_.scroll_to(view_.scroll() - 300.0f);
  while (view_.animate()) {
  }
  const size_t shown = view_.row_at_page(1.0f);
  view_.set_bounds(560.0f, 800.0f);
  shot(L"13-narrower-scrolled.png");
  const size_t now = view_.row_at_page(1.0f);
  check(now == shown, "a narrower page stays on the row it was on: row " + std::to_string(shown) + ", then " + std::to_string(now));
  view_.set_bounds(1100.0f, 800.0f);

  write_text(directory + L"\\report.txt", report);
  return failures == 0 ? 0 : 1;
}

}  // namespace zmora
