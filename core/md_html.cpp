#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "md_parse_impl.h"
#include "utf8.h"

namespace zmora {

namespace {

using md::kAutolinkBare;
using md::kAutolinkBareEmail;

bool is_www(std::string_view text) {
  static const char kPrefix[] = "www.";
  if (text.size() < 4) return false;
  for (size_t i = 0; i < 4; ++i) {
    const char c = text[i] >= 'A' && text[i] <= 'Z' ? static_cast<char>(text[i] + 32) : text[i];
    if (c != kPrefix[i]) return false;
  }
  return true;
}

class HtmlRenderer {
 public:
  explicit HtmlRenderer(const Document& doc) : doc_(doc) {}

  std::string run() {
    children(doc_.root, false);
    render_footnotes();
    return std::move(out_);
  }

 private:
  void cr() {
    if (!out_.empty() && out_.back() != '\n') out_.push_back('\n');
  }

  void escape(std::string_view text) {
    for (const char c : text) {
      switch (c) {
        case '&':
          out_ += "&amp;";
          break;
        case '<':
          out_ += "&lt;";
          break;
        case '>':
          out_ += "&gt;";
          break;
        case '"':
          out_ += "&quot;";
          break;
        default:
          out_.push_back(c);
      }
    }
  }

  static bool is_href_safe(unsigned char c) {
    return is_ascii_alnum(static_cast<char>(c)) || std::strchr("-_.+!*(),%#@?=;:/~$", c) != nullptr;
  }

  void href(std::string_view url) {
    static const char* kHex = "0123456789ABCDEF";
    for (const unsigned char c : url) {
      if (c == '&') {
        out_ += "&amp;";  // frequent in URLs; needs escaping only in this attribute context
      } else if (is_href_safe(c)) {
        out_.push_back(static_cast<char>(c));
      } else {
        out_ += '%';
        out_.push_back(kHex[c >> 4]);
        out_.push_back(kHex[c & 15]);
      }
    }
  }

  // Decodes backslash escapes and entities in `text`[start, end), escaping for HTML.
  void decoded_text(std::string_view text, uint32_t start, uint32_t end) {
    if (start == kNone || end == kNone || start >= end) return;
    const size_t stop = std::min<size_t>(end, text.size());
    size_t i = start;
    while (i < stop) {
      const char c = text[i];
      if (c == '\\' && i + 1 < stop && md::is_ascii_punctuation(text[i + 1])) {
        escape(text.substr(i + 1, 1));
        i += 2;
      } else if (c == '&') {
        std::string decoded;
        const size_t used = md::decode_entity(text.substr(i, stop - i), decoded);
        if (used > 0) {
          escape(decoded);
          i += used;
        } else {
          escape(text.substr(i, 1));
          ++i;
        }
      } else {
        escape(text.substr(i, 1));
        ++i;
      }
    }
  }

  static std::string slice(std::string_view text, uint32_t start, uint32_t end) {
    if (start == kNone || end == kNone || end <= start || start >= text.size()) return std::string();
    return std::string(text.substr(start, std::min<size_t>(end, text.size()) - start));
  }

  static std::string_view raw(std::string_view text, uint32_t start, uint32_t end) {
    if (start == kNone || end == kNone || end <= start || start >= text.size()) return std::string_view();
    return text.substr(start, std::min<size_t>(end, text.size()) - start);
  }

  // ---- Blocks ----

  void children(const Block* parent, bool tight) {
    for (const Block* block = parent->first_child; block; block = block->next) block_open(block, tight);
  }

  void block_open(const Block* block, bool tight) {
    char buffer[64];
    switch (block->type) {
      case BlockType::Paragraph:
        if (block->defs_only) return;
        if (!tight) {
          cr();
          out_ += "<p>";
        }
        inlines(block->inlines, block->inline_root, doc_.content(*block), false);
        if (!tight) {
          out_ += "</p>";
          cr();
        }
        break;
      case BlockType::Heading:
        cr();
        std::snprintf(buffer, sizeof buffer, "<h%u>", block->heading_level);
        out_ += buffer;
        inlines(block->inlines, block->inline_root, doc_.content(*block), false);
        std::snprintf(buffer, sizeof buffer, "</h%u>", block->heading_level);
        out_ += buffer;
        cr();
        break;
      case BlockType::ThematicBreak:
        cr();
        out_ += "<hr />";
        cr();
        break;
      case BlockType::CodeBlock: {
        cr();
        out_ += "<pre><code";
        const std::string language = doc_.code_language(*block);
        if (!language.empty()) {
          out_ += " class=\"language-";
          escape(language);
          out_ += '"';
        }
        out_ += '>';
        std::string code = doc_.content(*block);
        if (!code.empty()) code.push_back('\n');
        escape(code);
        out_ += "</code></pre>";
        cr();
        break;
      }
      case BlockType::Blockquote: {
        cr();
        if (block->alert == AlertKind::None) {
          out_ += "<blockquote>\n";
          children(block, false);
          out_ += "</blockquote>\n";
        } else {
          static const char* const kNames[] = {"", "note", "tip", "important", "warning", "caution"};
          static const char* const kTitles[] = {"", "Note", "Tip", "Important", "Warning", "Caution"};
          const size_t kind = static_cast<size_t>(block->alert);
          out_ += "<div class=\"zmora-alert zmora-alert-";
          out_ += kNames[kind];
          out_ += "\">\n<p class=\"zmora-alert-title\">";
          out_ += kTitles[kind];
          out_ += "</p>\n";
          children(block, false);
          out_ += "</div>\n";
        }
        break;
      }
      case BlockType::List:
        cr();
        if (block->list_kind != ListKind::Ordered) {
          out_ += "<ul>";
        } else if (block->start_number != 1) {
          std::snprintf(buffer, sizeof buffer, "<ol start=\"%u\">", block->start_number);
          out_ += buffer;
        } else {
          out_ += "<ol>";
        }
        cr();
        children(block, block->tight);
        out_ += block->list_kind == ListKind::Ordered ? "</ol>" : "</ul>";
        cr();
        break;
      case BlockType::ListItem: {
        cr();
        const bool task = block->checkbox != CheckboxState::None;
        out_ += task ? "<li class=\"task-list-item\">" : "<li>";
        if (task) {
          out_ += block->checkbox == CheckboxState::Checked
                      ? "<input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled=\"\" checked=\"\"> "
                      : "<input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled=\"\"> ";
        }
        children(block, tight);
        out_ += "</li>";
        cr();
        break;
      }
      case BlockType::HtmlBlock: {
        cr();
        std::string html = doc_.content(*block);
        if (html.empty() || html.back() != '\n') html.push_back('\n');
        out_ += html;
        break;
      }
      case BlockType::Table:
        table(*block);
        break;
      case BlockType::MathBlock:
        cr();
        out_ += "<div class=\"zmora-math-block\">\n$$\n";
        escape(doc_.content(*block));
        out_ += "\n$$\n</div>\n";
        break;
      case BlockType::Toc:
        cr();
        out_ += "<nav class=\"zmora-toc\">\n";
        toc();
        out_ += "</nav>\n";
        break;
      case BlockType::FootnoteDef:
      case BlockType::FrontMatter:
      case BlockType::Document:
        break;
    }
  }

  void table(const Block& block) {
    cr();
    out_ += "<table>\n";
    if (!block.rows.empty()) {
      const std::string line(doc_.line(block.line_start));
      out_ += "<thead>\n<tr>\n";
      for (const TableCell& cell : block.rows[0].cells) table_cell("th", cell, line, block.inlines);
      out_ += "</tr>\n</thead>\n";
      if (block.rows.size() > 2) {
        out_ += "<tbody>\n";
        for (size_t r = 2; r < block.rows.size(); ++r) {
          const std::string row_line(doc_.line(block.line_start + r));
          out_ += "<tr>\n";
          for (const TableCell& cell : block.rows[r].cells) table_cell("td", cell, row_line, block.inlines);
          out_ += "</tr>\n";
        }
        out_ += "</tbody>\n";
      }
    }
    out_ += "</table>\n";
  }

  void table_cell(const char* tag, const TableCell& cell, std::string_view line, const std::vector<InlineNode>& arena) {
    out_ += '<';
    out_ += tag;
    switch (cell.alignment) {
      case Align::Left:
        out_ += " align=\"left\"";
        break;
      case Align::Center:
        out_ += " align=\"center\"";
        break;
      case Align::Right:
        out_ += " align=\"right\"";
        break;
      case Align::None:
        break;
    }
    out_ += '>';
    table_cell_ = true;
    inlines(arena, cell.inline_root, line, false);
    table_cell_ = false;
    out_ += "</";
    out_ += tag;
    out_ += ">\n";
  }

  void toc() {
    int previous = 0;
    for (const Block* heading : doc_.headings) {
      const int level = heading->heading_level;
      if (previous == 0) {
        out_ += "<ul>\n";
      } else if (level > previous) {
        for (int opened = previous; opened < level; ++opened) out_ += "<ul>\n";
      } else {
        out_ += "</li>\n";
        for (int closed = previous; closed > level; --closed) out_ += "</ul>\n</li>\n";
      }
      out_ += "<li>";
      inlines(heading->inlines, heading->inline_root, doc_.content(*heading), false);
      previous = level;
    }
    if (previous != 0) {
      out_ += "</li>\n";
      for (int closed = previous; closed > 1; --closed) out_ += "</ul>\n</li>\n";
      out_ += "</ul>\n";
    }
  }

  std::string_view footnote_label(const Block* def) const {
    return raw(doc_.line(def->line_start), def->label_start, def->label_end);
  }

  void render_footnotes() {
    if (doc_.footnotes.empty()) return;
    cr();
    out_ += "<div class=\"zmora-footnotes\">\n<hr />\n<ol>\n";
    for (const Block* def : doc_.footnotes) {
      out_ += "<li id=\"zmora-fn-";
      escape(footnote_label(def));
      out_ += "\">\n";
      children(def, false);
      out_ += "<a href=\"#zmora-fnref-";
      escape(footnote_label(def));
      out_ += "\" class=\"zmora-footnote-backref\">\xE2\x86\xA9\xEF\xB8\x8E</a></li>\n";
    }
    out_ += "</ol>\n</div>\n";
  }

  // ---- Inlines ----

  struct Target {
    std::string destination;
    std::string title;
  };

  Target link_target(const InlineNode& node, std::string_view text) const {
    Target target;
    if (node.by_reference) {
      const LinkDef* definition = doc_.find_link(md::normalize_label(raw(text, node.label_start, node.label_end)));
      if (definition) {
        target.destination = definition->destination;
        target.title = definition->title;
      }
    } else {
      target.destination = md::decode_plain(raw(text, node.dest_start, node.dest_end));
      if (node.title_start != kNone) target.title = md::decode_plain(raw(text, node.title_start, node.title_end));
    }
    return target;
  }

  // `destination` and `title` name the attributes; the caller supplies the attribute names.
  void destination_attribute(const Target& target) {
    out_ += "=\"";
    href(target.destination);
    out_ += '"';
  }

  void title_attribute(const Target& target) {
    if (target.title.empty()) return;
    out_ += " title=\"";
    escape(target.title);
    out_ += '"';
  }

  std::string autolink_href(const InlineNode& node, std::string_view text) const {
    if (node.delimiter_length == kAutolinkBare) {
      const std::string body(raw(text, node.start, node.end));
      return is_www(body) ? "http://" + body : body;
    }
    if (node.delimiter_length == kAutolinkBareEmail) return "mailto:" + std::string(raw(text, node.start, node.end));
    // Angle-bracket autolinks are taken literally: no escapes or entities are decoded.
    const std::string body(raw(text, node.content_start, node.content_end));
    return node.delimiter_length == md::kAutolinkEmail ? "mailto:" + body : body;
  }

  // Outputs a node's opening half. Returns true when a closing tag is owed afterwards.
  bool enter(const InlineNode& node, const std::vector<InlineNode>& arena, std::string_view text, bool plain) {
    switch (node.type) {
      case InlineType::Text:
        decoded_text(text, node.start, node.end);
        return false;
      case InlineType::Code: {
        std::string code = slice(text, node.content_start, node.content_end);
        std::replace(code.begin(), code.end(), '\n', ' ');
        // A table cell keeps its pipe behind a backslash even inside code, and shows only the pipe.
        if (table_cell_) {
          for (size_t at = code.find("\\|"); at != std::string::npos; at = code.find("\\|", at)) code.erase(at, 1);
        }
        out_ += "<code>";
        escape(code);
        out_ += "</code>";
        return false;
      }
      case InlineType::Softbreak:
        out_ += plain ? " " : "\n";
        return false;
      case InlineType::Hardbreak:
        out_ += plain ? " " : "<br />\n";
        return false;
      case InlineType::Emphasis:
        if (plain) return false;
        out_ += "<em>";
        return true;
      case InlineType::Strong:
        if (plain) return false;
        out_ += "<strong>";
        return true;
      case InlineType::Strikethrough:
        if (plain) return false;
        out_ += "<del>";
        return true;
      case InlineType::Highlight:
        if (plain) return false;
        out_ += "<mark>";
        return true;
      case InlineType::Link: {
        if (plain) return false;
        const Target target = link_target(node, text);
        out_ += "<a href";
        destination_attribute(target);
        title_attribute(target);
        out_ += '>';
        return true;
      }
      case InlineType::Image: {
        if (plain) {
          // Plain text stands in for a missing image, so nested images reduce to their own alt text.
          if (node.first_child != kNone) inlines(arena, node.first_child, text, true);
          return false;
        }
        const Target target = link_target(node, text);
        out_ += "<img src";
        destination_attribute(target);
        out_ += " alt=\"";
        if (node.first_child != kNone) {
          // The alt text is the plain rendering of the children, collected separately.
          std::string head = std::move(out_);
          out_.clear();
          inlines(arena, node.first_child, text, true);
          head += out_;
          out_ = std::move(head);
        }
        out_ += '"';
        title_attribute(target);
        out_ += " />";
        return false;
      }
      case InlineType::Math:
        if (plain) {
          escape(raw(text, node.content_start, node.content_end));
        } else {
          out_ += "<span class=\"zmora-math\">";
          escape(raw(text, node.start, node.end));
          out_ += "</span>";
        }
        return false;
      case InlineType::FootnoteRef: {
        const std::string_view label = raw(text, node.label_start, node.label_end);
        size_t number = 0;
        for (const Block* def : doc_.footnotes) {
          ++number;
          if (footnote_label(def) == label) break;
        }
        out_ += "<sup class=\"zmora-footnote-ref\"><a href=\"#zmora-fn-";
        escape(label);
        out_ += "\" id=\"zmora-fnref-";
        escape(label);
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "\">%zu</a></sup>", number);
        out_ += buffer;
        return false;
      }
      case InlineType::RawHtml:
        if (!plain) out_.append(raw(text, node.start, node.end));
        return false;
      case InlineType::Literal:
        return false;
      case InlineType::Autolink: {
        const bool bare = node.delimiter_length >= kAutolinkBare;
        const std::string_view shown = bare ? raw(text, node.start, node.end) : raw(text, node.content_start, node.content_end);
        if (plain) {
          escape(shown);
          return false;
        }
        out_ += "<a href=\"";
        href(autolink_href(node, text));
        out_ += "\">";
        escape(shown);
        out_ += "</a>";
        return false;
      }
    }
    return false;
  }

  void leave(const InlineNode& node) {
    switch (node.type) {
      case InlineType::Emphasis:
        out_ += "</em>";
        break;
      case InlineType::Strong:
        out_ += "</strong>";
        break;
      case InlineType::Strikethrough:
        out_ += "</del>";
        break;
      case InlineType::Highlight:
        out_ += "</mark>";
        break;
      case InlineType::Link:
        out_ += "</a>";
        break;
      default:
        break;
    }
  }

  // Explicit stack: emphasis and links may nest arbitrarily deep.
  void inlines(const std::vector<InlineNode>& arena, uint32_t first, std::string_view text, bool plain) {
    struct Open {
      uint32_t node;
      bool closing_tag;
    };
    std::vector<Open> stack;
    uint32_t index = first;
    while (index != kNone || !stack.empty()) {
      if (index == kNone) {
        const Open open = stack.back();
        stack.pop_back();
        if (open.closing_tag) leave(arena[open.node]);
        index = arena[open.node].next;
        continue;
      }
      const InlineNode& node = arena[index];
      if (node.first_child != kNone && node.type != InlineType::Image) {
        stack.push_back(Open{index, enter(node, arena, text, plain)});
        index = node.first_child;
      } else {
        if (enter(node, arena, text, plain)) leave(node);  // a childless link still closes
        index = node.next;
      }
    }
  }

  const Document& doc_;
  std::string out_;
  bool table_cell_ = false;
};

}  // namespace

std::string render_html(const Document& doc) {
  return HtmlRenderer(doc).run();
}

}  // namespace zmora
