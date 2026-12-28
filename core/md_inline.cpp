#include <algorithm>
#include <cstring>

#include "md_parse_impl.h"
#include "utf8.h"

namespace zmora::md {
namespace {

constexpr size_t kNpos = std::string::npos;
constexpr size_t kMaxLinkLabel = 999;

char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool is_html_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool starts_with_ci(std::string_view text, size_t pos, std::string_view prefix) {
  if (pos + prefix.size() > text.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (ascii_lower(text[pos + i]) != prefix[i]) return false;
  }
  return true;
}

// The code point ending at `pos`, or 0 at the start of the text.
uint32_t char_before(std::string_view text, size_t pos) {
  if (pos == 0 || pos > text.size()) return 0;
  size_t length = 0;
  return utf8_decode(text.substr(utf8_prev(text, pos)), length);
}

uint32_t char_at(std::string_view text, size_t pos, size_t& length) {
  if (pos >= text.size()) {
    length = 0;
    return 0;
  }
  return utf8_decode(text.substr(pos), length);
}

// ---- Flat tree built while scanning; emphasis and links are resolved afterwards. ----

enum ItemKind : uint8_t { kItemText = 0, kItemDelimiter = 1, kItemBracket = 2 };

struct Item {
  InlineType type = InlineType::Text;
  ItemKind kind = kItemText;
  bool by_reference = false;
  bool removed = false;
  uint32_t start = 0;
  uint32_t end = 0;
  uint32_t content_start = 0;
  uint32_t content_end = 0;
  uint32_t dest_start = kNone;
  uint32_t dest_end = kNone;
  uint32_t title_start = kNone;
  uint32_t title_end = kNone;
  uint32_t label_start = kNone;
  uint32_t label_end = kNone;
  uint32_t open_start = kNone;
  uint32_t open_end = kNone;
  uint32_t close_start = kNone;
  uint32_t close_end = kNone;
  uint32_t detail = 0;
  uint32_t prev = kNone;
  uint32_t next = kNone;
  uint32_t first_child = kNone;
  uint32_t last_child = kNone;
};

struct Delimiter {
  uint32_t prev = kNone;
  uint32_t next = kNone;
  char ch = 0;
  uint32_t length = 0;
  uint32_t orig_length = 0;
  bool can_open = false;
  bool can_close = false;
  uint32_t item = kNone;
};

struct Bracket {
  bool image = false;
  bool active = true;
  uint32_t previous_delim = kNone;
  uint32_t item = kNone;
  uint32_t position = 0;
};

class InlineParser {
 public:
  InlineParser(Document& doc, const ParseOptions& options, std::string_view text, size_t base,
               std::vector<InlineNode>& out)
      : doc_(doc), options_(options), text_(text), base_(base), out_(out) {}

  void run() {
    scan();
    process_emphasis(kNone);
    emit_all();
  }

 private:
  // ---- Item list ----

  uint32_t add_item(InlineType type, ItemKind kind, uint32_t start, uint32_t end) {
    items_.push_back(Item());
    Item& item = items_.back();
    item.type = type;
    item.kind = kind;
    item.start = start;
    item.end = end;
    item.content_start = start;
    item.content_end = end;
    return static_cast<uint32_t>(items_.size() - 1);
  }

  void link_after(uint32_t before, uint32_t index) {
    items_[index].prev = before;
    if (before == kNone) {
      items_[index].next = head_;
      if (head_ != kNone) items_[head_].prev = index;
      head_ = index;
    } else {
      items_[index].next = items_[before].next;
      if (items_[before].next != kNone) items_[items_[before].next].prev = index;
      items_[before].next = index;
    }
    if (items_[index].next == kNone) tail_ = index;
  }

  void append_item(uint32_t index) { link_after(tail_, index); }

  void unlink_item(uint32_t index) {
    const uint32_t prev = items_[index].prev;
    const uint32_t next = items_[index].next;
    if (prev != kNone) items_[prev].next = next;
    else head_ = next;
    if (next != kNone) items_[next].prev = prev;
    else tail_ = prev;
    items_[index].prev = items_[index].next = kNone;
    items_[index].removed = true;
  }

  // Joins the run of items [first, last] into its own list.
  void detach_run(uint32_t first, uint32_t last) {
    items_[first].prev = kNone;
    items_[last].next = kNone;
  }

  // Adds plain text, extending the previous text item when it is adjacent.
  void push_text(uint32_t start, uint32_t end) {
    if (start == end) return;
    if (tail_ != kNone && items_[tail_].type == InlineType::Text && items_[tail_].kind == kItemText &&
        items_[tail_].end == start) {
      items_[tail_].end = end;
      items_[tail_].content_end = end;
      return;
    }
    append_item(add_item(InlineType::Text, kItemText, start, end));
  }

  // ---- Delimiter stack ----

  void push_delimiter(char ch, uint32_t length, bool can_open, bool can_close, uint32_t item) {
    delims_.push_back(Delimiter{last_delim_, kNone, ch, length, length, can_open, can_close, item});
    const uint32_t index = static_cast<uint32_t>(delims_.size() - 1);
    if (last_delim_ != kNone) delims_[last_delim_].next = index;
    else first_delim_ = index;
    last_delim_ = index;
  }

  void remove_delimiter(uint32_t index) {
    const uint32_t prev = delims_[index].prev;
    const uint32_t next = delims_[index].next;
    if (prev != kNone) delims_[prev].next = next;
    else first_delim_ = next;
    if (next != kNone) delims_[next].prev = prev;
    else last_delim_ = prev;
    delims_[index].prev = delims_[index].next = kNone;
  }

  // ---- Scanning ----

  bool is_special(char c) {
    return c == '\\' || c == '\n' || c == '`' || c == '*' || c == '_' || c == '[' || c == ']' || c == '<' || c == '&' ||
           c == '!' || c == '$' || (c == '~' && options_.gfm) || (c == '=' && options_.highlight);
  }

  size_t run_length(char c, size_t pos) const {
    size_t end = pos;
    while (end < text_.size() && text_[end] == c) ++end;
    return end - pos;
  }

  void scan_delims(size_t pos, size_t length, char c, bool& can_open, bool& can_close) const {
    const bool before_ws = pos == 0 || is_unicode_whitespace(char_before(text_, pos));
    const bool before_punct = pos != 0 && is_unicode_punctuation(char_before(text_, pos));
    const size_t after_pos = pos + length;
    size_t after_length = 0;
    const uint32_t after = char_at(text_, after_pos, after_length);
    const bool after_ws = after_pos >= text_.size() || is_unicode_whitespace(after);
    const bool after_punct = after_pos < text_.size() && is_unicode_punctuation(after);

    const bool left_flanking = !after_ws && (!after_punct || before_ws || before_punct);
    const bool right_flanking = !before_ws && (!before_punct || after_ws || after_punct);
    if (c == '_') {
      can_open = left_flanking && (!right_flanking || before_punct);
      can_close = right_flanking && (!left_flanking || after_punct);
    } else {
      can_open = left_flanking;
      can_close = right_flanking;
    }
  }

  size_t handle_newline(size_t pos) {
    // Two or more trailing spaces make a hard line break; they are removed either way.
    uint32_t spaces = 0;
    if (tail_ != kNone && items_[tail_].type == InlineType::Text && items_[tail_].kind == kItemText) {
      while (items_[tail_].end > items_[tail_].start && text_[items_[tail_].end - 1] == ' ') {
        --items_[tail_].end;
        --items_[tail_].content_end;
        ++spaces;
      }
      if (items_[tail_].end == items_[tail_].start) unlink_item(tail_);
    }
    size_t next = pos + 1;
    while (next < text_.size() && text_[next] == ' ') ++next;
    append_item(add_item(spaces >= 2 ? InlineType::Hardbreak : InlineType::Softbreak, kItemText,
                         static_cast<uint32_t>(pos), static_cast<uint32_t>(next)));
    return next;
  }

  size_t handle_backticks(size_t pos) {
    const size_t run = backtick_run(text_, pos);
    size_t content_start = 0;
    size_t content_end = 0;
    const size_t end = find_code_span(text_, pos, content_start, content_end);
    charge((end == kNpos ? text_.size() : end) - pos);
    if (end == kNpos) {
      push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + run));
      return pos + run;
    }
    // A content of spaces is kept; otherwise one leading and trailing space or line
    // ending is dropped.
    bool all_spaces = true;
    for (size_t i = content_start; i < content_end; ++i) {
      if (text_[i] != ' ' && text_[i] != '\n') all_spaces = false;
    }
    if (!all_spaces && content_end - content_start >= 2 && (text_[content_start] == ' ' || text_[content_start] == '\n') &&
        (text_[content_end - 1] == ' ' || text_[content_end - 1] == '\n')) {
      ++content_start;
      --content_end;
    }
    const uint32_t item = add_item(InlineType::Code, kItemText, static_cast<uint32_t>(pos), static_cast<uint32_t>(end));
    items_[item].content_start = static_cast<uint32_t>(content_start);
    items_[item].content_end = static_cast<uint32_t>(content_end);
    items_[item].detail = static_cast<uint32_t>(run);
    append_item(item);
    return end;
  }

  size_t handle_delim(size_t pos) {
    const char c = text_[pos];
    const size_t length = run_length(c, pos);
    if (options_.gfm && c == '_' && within_email_local(pos)) {
      push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + length));
      return pos + length;
    }
    const bool enabled = (c == '*' || c == '_') || (c == '~' && options_.gfm) || (c == '=' && options_.highlight);
    const bool usable = enabled && (c == '~' ? length <= 2 : c == '=' ? length == 2 : true);
    if (!usable) {
      push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + length));
      return pos + length;
    }
    bool can_open = false;
    bool can_close = false;
    scan_delims(pos, length, c, can_open, can_close);
    const uint32_t item = add_item(InlineType::Text, kItemDelimiter, static_cast<uint32_t>(pos),
                                   static_cast<uint32_t>(pos + length));
    append_item(item);
    if (can_open || can_close) push_delimiter(c, static_cast<uint32_t>(length), can_open, can_close, item);
    return pos + length;
  }

  size_t handle_open_bracket(size_t pos, bool image) {
    // `[^label]` is a reference only when the note exists; otherwise it is text, like
    // any other bracket pair that does not resolve.
    if (!image && options_.footnotes && pos + 1 < text_.size() && text_[pos + 1] == '^') {
      size_t close = pos + 2;
      while (close < text_.size() && !is_html_space(text_[close]) && text_[close] != '[' && text_[close] != ']') {
        ++close;
      }
      if (close > pos + 2 && close < text_.size() && text_[close] == ']' &&
          doc_.find_footnote(text_.substr(pos + 2, close - (pos + 2))) != nullptr) {
        const uint32_t item = add_item(InlineType::FootnoteRef, kItemText, static_cast<uint32_t>(pos),
                                       static_cast<uint32_t>(close + 1));
        items_[item].label_start = static_cast<uint32_t>(pos + 2);
        items_[item].label_end = static_cast<uint32_t>(close);
        append_item(item);
        return close + 1;
      }
    }
    // Deeply nested brackets only cost time; beyond a sane depth they are plain text.
    if (brackets_.size() >= kMaxBracketDepth) {
      push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + (image ? 2 : 1)));
      return pos + (image ? 2 : 1);
    }
    const uint32_t item = add_item(InlineType::Text, kItemBracket, static_cast<uint32_t>(pos),
                                   static_cast<uint32_t>(pos + (image ? 2 : 1)));
    append_item(item);
    brackets_.push_back(Bracket{image, true, last_delim_, item, static_cast<uint32_t>(pos + (image ? 2 : 1))});
    return pos + (image ? 2 : 1);
  }

  // Skips whitespace that may contain at most one line ending. Returns npos otherwise.
  size_t skip_link_whitespace(size_t pos) const {
    size_t newlines = 0;
    while (pos < text_.size()) {
      const char c = text_[pos];
      if (c == '\n') {
        if (++newlines > 1) return kNpos;
      } else if (c != ' ' && c != '\t') {
        break;
      }
      ++pos;
    }
    return pos;
  }

  // Link destination at `pos` (after the opening parenthesis). Returns its end.
  size_t scan_destination(size_t pos, size_t& start, size_t& end) {
    if (pos >= text_.size()) return kNpos;
    if (text_[pos] == '<') {
      size_t p = pos + 1;
      while (p < text_.size()) {
        const char c = text_[p];
        if (c == '>') {
          start = pos + 1;
          end = p;
          return p + 1;
        }
        if (c == '\n' || c == '<') return kNpos;
        p += (c == '\\' && p + 1 < text_.size() && is_ascii_punctuation(text_[p + 1])) ? 2 : 1;
      }
      return kNpos;
    }
    size_t depth = 0;
    size_t p = pos;
    while (p < text_.size()) {
      const char c = text_[p];
      if (c == '\\' && p + 1 < text_.size() && is_ascii_punctuation(text_[p + 1])) {
        p += 2;
        continue;
      }
      if (c == '(') {
        ++depth;
      } else if (c == ')') {
        if (depth == 0) break;
        --depth;
      } else if (is_html_space(c)) {
        break;
      }
      ++p;
    }
    // Unbalanced parentheses let the scan run on; `[a](b[a](b` would rescan the block
    // for every `](`.
    charge(p - pos);
    if (depth != 0) return kNpos;
    start = pos;
    end = p;
    return p;
  }

  // Link title at `pos`. Returns its end (after the closing quote).
  size_t scan_title(size_t pos, size_t& start, size_t& end) const {
    if (pos >= text_.size()) return kNpos;
    const char open = text_[pos];
    const char close = open == '(' ? ')' : open;
    if (open != '"' && open != '\'' && open != '(') return kNpos;
    size_t p = pos + 1;
    while (p < text_.size()) {
      const char c = text_[p];
      if (c == close) {
        start = pos + 1;
        end = p;
        return p + 1;
      }
      if (c == '\\' && p + 1 < text_.size() && is_ascii_punctuation(text_[p + 1])) {
        p += 2;
        continue;
      }
      ++p;
    }
    return kNpos;
  }

  // `(destination "title")` starting at `pos`. Returns the end, or npos.
  size_t parse_inline_link(size_t pos, uint32_t& dest_start, uint32_t& dest_end, uint32_t& title_start,
                           uint32_t& title_end) {
    size_t dest_from = 0;
    size_t dest_to = 0;
    size_t p = skip_link_whitespace(pos + 1);
    if (p == kNpos) return kNpos;
    p = scan_destination(p, dest_from, dest_to);
    if (p == kNpos) return kNpos;
    // An empty destination is allowed only as `()`: nothing else may follow it.
    if (dest_to == dest_from) return p < text_.size() && text_[p] == ')' ? p + 1 : kNpos;
    dest_start = static_cast<uint32_t>(dest_from);
    dest_end = static_cast<uint32_t>(dest_to);
    title_start = title_end = kNone;

    const size_t after_dest = p;
    p = skip_link_whitespace(p);
    if (p == kNpos) return kNpos;
    if (p >= text_.size()) return kNpos;

    if (text_[p] != ')') {
      // A title must be separated from the destination by whitespace.
      if (p == after_dest) return kNpos;
      size_t title_from = 0;
      size_t title_to = 0;
      const size_t after_title = scan_title(p, title_from, title_to);
      if (after_title == kNpos) return kNpos;
      title_start = static_cast<uint32_t>(title_from);
      title_end = static_cast<uint32_t>(title_to);
      p = skip_link_whitespace(after_title);
      if (p == kNpos || p >= text_.size() || text_[p] != ')') return kNpos;
    }
    return p + 1;
  }

  // `[label]` starting at `pos`. Returns the end, or npos when the label is invalid.
  size_t scan_bracketed_label(size_t pos, size_t& start, size_t& end) const {
    if (pos >= text_.size() || text_[pos] != '[') return kNpos;
    size_t p = pos + 1;
    bool nonblank = false;
    while (p < text_.size()) {
      const char c = text_[p];
      if (c == '\\' && p + 1 < text_.size() && is_ascii_punctuation(text_[p + 1])) {
        p += 2;
        nonblank = true;
        continue;
      }
      if (c == '[') return kNpos;
      if (c == ']') {
        if (!nonblank || p - pos - 1 > kMaxLinkLabel) return kNpos;
        start = pos + 1;
        end = p;
        return p + 1;
      }
      if (c == '`') {
        size_t content_start = 0;
        size_t content_end = 0;
        const size_t span_end = find_code_span(text_, p, content_start, content_end);
        p = span_end == kNpos ? p + backtick_run(text_, p) : span_end;
        nonblank = true;
        continue;
      }
      nonblank = nonblank || !is_html_space(c);
      ++p;
    }
    return kNpos;
  }

  const LinkDef* lookup_label(size_t start, size_t end) const {
    // Labels longer than this can never name a definition; without the check a
    // paragraph of nested brackets would be re-normalized for every `]`.
    if (end - start > kMaxLinkLabel) return nullptr;
    const std::string normalized = normalize_label(text_.substr(start, end - start));
    return normalized.empty() ? nullptr : doc_.find_link(normalized);
  }

  size_t handle_close_bracket(size_t pos) {
    const size_t bracket_pos = pos;
    ++pos;
    if (brackets_.empty()) {
      push_text(static_cast<uint32_t>(bracket_pos), static_cast<uint32_t>(pos));
      return pos;
    }
    const Bracket opener = brackets_.back();
    if (!opener.active) {
      brackets_.pop_back();
      push_text(static_cast<uint32_t>(bracket_pos), static_cast<uint32_t>(pos));
      return pos;
    }

    uint32_t dest_start = kNone;
    uint32_t dest_end = kNone;
    uint32_t title_start = kNone;
    uint32_t title_end = kNone;
    bool by_reference = false;
    uint32_t label_start = kNone;
    uint32_t label_end = kNone;
    size_t after = pos;
    bool found = false;

    if (pos < text_.size() && text_[pos] == '(') {
      const size_t end = parse_inline_link(pos, dest_start, dest_end, title_start, title_end);
      if (end != kNpos) {
        after = end;
        found = true;
      }
    }
    if (!found) {
      // Reference link: full `[label]`, collapsed `[]`, or shortcut.
      const bool bracketed = pos < text_.size() && text_[pos] == '[';
      size_t label_from = opener.position;
      size_t label_to = bracket_pos;
      size_t label_end_pos = pos;
      if (bracketed) {
        if (pos + 1 < text_.size() && text_[pos + 1] == ']') {
          // Collapsed reference `[]`: the text inside the first brackets is the label.
          label_end_pos = pos + 2;
        } else {
          size_t from = 0;
          size_t to = 0;
          const size_t end = scan_bracketed_label(pos, from, to);
          if (end != kNpos) {
            label_end_pos = end;
            label_from = from;
            label_to = to;
          } else {
            label_from = label_to = 0;  // invalid label
          }
        }
      }
      if (label_from != label_to && lookup_label(label_from, label_to)) {
        after = label_end_pos;
        found = true;
        by_reference = true;
        label_start = static_cast<uint32_t>(label_from);
        label_end = static_cast<uint32_t>(label_to);
      }
    }
    if (!found) {
      // Not a link: the bracket is plain text and is gone for good.
      brackets_.pop_back();
      push_text(static_cast<uint32_t>(bracket_pos), static_cast<uint32_t>(pos));
      return pos;
    }

    if (!opener.image) {
      // Links cannot contain links: deactivate every earlier link bracket.
      for (Bracket& bracket : brackets_) bracket.active = bracket.image;
    }

    // Resolve emphasis inside the link text before wrapping it.
    process_emphasis(opener.previous_delim);

    const uint32_t opener_prev = items_[opener.item].prev;
    const uint32_t first = items_[opener.item].next;
    const uint32_t last = tail_;
    unlink_item(opener.item);
    // Cut the link text out of the main list; it becomes the node's children.
    if (opener_prev != kNone) items_[opener_prev].next = kNone;
    else head_ = kNone;
    tail_ = opener_prev;
    brackets_.pop_back();

    const InlineType type = opener.image ? InlineType::Image : InlineType::Link;
    const uint32_t node = add_item(type, kItemText, items_[opener.item].start, static_cast<uint32_t>(after));
    items_[node].content_start = opener.position;
    items_[node].content_end = static_cast<uint32_t>(bracket_pos);
    items_[node].dest_start = dest_start;
    items_[node].dest_end = dest_end;
    items_[node].title_start = title_start;
    items_[node].title_end = title_end;
    items_[node].by_reference = by_reference;
    items_[node].label_start = label_start;
    items_[node].label_end = label_end;
    if (first != kNone) {
      detach_run(first, last);
      items_[node].first_child = first;
      items_[node].last_child = last;
    }
    link_after(opener_prev, node);
    return after;
  }

  size_t handle_pointy_bracket(size_t pos) {
    bool email = false;
    size_t reached = pos;
    const size_t autolink_end = scan_autolink(text_, pos, email, &reached);
    if (autolink_end != kNpos) {
      const uint32_t item = add_item(InlineType::Autolink, kItemText, static_cast<uint32_t>(pos),
                                     static_cast<uint32_t>(autolink_end));
      items_[item].content_start = static_cast<uint32_t>(pos + 1);
      items_[item].content_end = static_cast<uint32_t>(autolink_end - 1);
      items_[item].detail = email ? kAutolinkEmail : kAutolinkUri;
      append_item(item);
      return autolink_end;
    }
    size_t html_reached = pos;
    const size_t html_end = scan_html_raw(text_, pos, &html_reached);
    // A tag and an autolink report how far they looked. Anything else here (a comment,
    // an instruction, a declaration, CDATA) scans to its closing string, or to the end
    // of the text when there is none.
    if (html_end == kNpos && text_.compare(pos, 2, "<!") != 0 && text_.compare(pos, 2, "<?") != 0) {
      charge(std::max(reached, html_reached) - pos);
    } else {
      charge((html_end == kNpos ? text_.size() : html_end) - pos);
    }
    if (html_end != kNpos) {
      append_item(add_item(InlineType::RawHtml, kItemText, static_cast<uint32_t>(pos), static_cast<uint32_t>(html_end)));
      return html_end;
    }
    push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + 1));
    return pos + 1;
  }

  size_t handle_math(size_t pos) {
    const size_t run = run_length('$', pos);
    if (run > 2) {
      push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + run));
      return pos + run;
    }
    const size_t body = pos + run;
    // The formula must start right away and stay on one line.
    if (body >= text_.size() || text_[body] == ' ' || text_[body] == '\t' || text_[body] == '\n' || text_[body] == '$') {
      push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(body));
      return body;
    }
    const size_t line_end = text_.find('\n', body);
    const size_t limit = line_end == kNpos ? text_.size() : line_end;
    // The closer hugs the formula: no whitespace before it and, for a single '$', no
    // digit after it.
    size_t close = kNpos;
    for (size_t probe = body; probe + run <= limit; ++probe) {
      if (text_[probe] != '$' || text_[probe + run - 1] != '$') continue;
      const char next = probe + run < text_.size() ? text_[probe + run] : '\0';
      const bool bad = text_[probe - 1] == ' ' || text_[probe - 1] == '\t' || (run == 1 && next >= '0' && next <= '9');
      if (!bad) {
        close = probe;
        break;
      }
    }
    // A closer that is found costs what the formula consumes; a missing one costs the line.
    charge((close == kNpos ? limit : close) - body);
    if (close == kNpos) {
      push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(body));
      return body;
    }
    const uint32_t item = add_item(InlineType::Math, kItemText, static_cast<uint32_t>(pos),
                                   static_cast<uint32_t>(close + run));
    items_[item].content_start = static_cast<uint32_t>(body);
    items_[item].content_end = static_cast<uint32_t>(close);
    items_[item].detail = static_cast<uint32_t>(run);
    append_item(item);
    return close + run;
  }

  // ---- Bare addresses, as GFM extends autolinks ----

  static bool is_domain_byte(char c) { return is_ascii_alnum(c) || c == '-' || c == '_'; }

  static bool is_email_local_byte(char c) {
    return is_ascii_alnum(c) || std::strchr("._+-", c) != nullptr;
  }

  // End of the valid domain starting at `pos`, or npos: segments of letters, digits, '-'
  // and '_' separated by periods, with a period present and no '_' in the last two segments.
  static size_t scan_domain(std::string_view text, size_t pos) {
    size_t end = pos;
    size_t periods = 0;
    size_t underscores[2] = {0, 0};
    while (end < text.size()) {
      const char c = text[end];
      if (is_domain_byte(c)) {
        underscores[1] += c == '_';
        ++end;
        continue;
      }
      // A period nothing follows ends the domain instead of separating two segments.
      if (c != '.' || end + 1 >= text.size() || !is_domain_byte(text[end + 1])) break;
      underscores[0] = underscores[1];
      underscores[1] = 0;
      ++periods;
      ++end;
    }
    if (periods == 0 || underscores[0] != 0 || underscores[1] != 0) return kNpos;
    return end;
  }

  // End of the domain of an email address starting right after '@': labels of letters,
  // digits and hyphens separated by periods, at least two of them and the last one
  // purely alphabetic.
  static size_t scan_email_domain(std::string_view text, size_t pos) {
    size_t end = pos;
    size_t labels = 0;
    size_t last_label = 0;
    for (;;) {
      const size_t label = end;
      while (end < text.size() && (is_ascii_alnum(text[end]) || text[end] == '-')) ++end;
      if (end == label) {
        if (labels == 0) return kNpos;
        --end;  // the final period belongs to what follows the address
        break;
      }
      if (text[end - 1] == '-' || end - label > 63) return kNpos;
      ++labels;
      last_label = label;
      if (end >= text.size() || text[end] != '.') break;
      ++end;
    }
    if (labels < 2 || end - last_label < 2) return kNpos;
    for (size_t i = last_label; i < end; ++i) {
      const char c = text[i];
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return kNpos;
    }
    return end;
  }

  // An address has to stand on its own: what precedes it is not a word character.
  bool stands_alone(size_t start) const {
    if (start == 0) return true;
    const char previous = text_[start - 1];
    return is_ascii_space(previous) || previous == '(' || previous == '*' || previous == '_' || previous == '~';
  }

  // End of what follows the domain of a bare address that began at `start`: up to
  // whitespace, '<' or a non-ASCII punctuation mark, with trailing punctuation and
  // unbalanced parentheses left out. Text in other scripts only ends the address at
  // punctuation, so `见https://example.com/中文，谢谢` splits where a reader expects.
  size_t scan_address_rest(size_t start, size_t pos) const {
    size_t end = pos;
    while (end < text_.size()) {
      const unsigned char c = static_cast<unsigned char>(text_[end]);
      if (c < 0x80) {
        if (c <= ' ' || c == '<' || c == 0x7F) break;
        ++end;
        continue;
      }
      size_t length = 0;
      const uint32_t cp = utf8_decode(text_.substr(end), length);
      if (length == 0 || is_unicode_whitespace(cp) || is_unicode_punctuation(cp)) break;
      end += length;
    }
    for (bool trimmed = true; trimmed && end > pos;) {
      trimmed = false;
      while (end > pos && std::strchr("?!.,:*_~'\";", text_[end - 1])) {
        --end;
        trimmed = true;
      }
      if (end > pos && text_[end - 1] == ')') {
        size_t open = 0;
        size_t close = 0;
        for (size_t i = start; i < end; ++i) open += text_[i] == '(', close += text_[i] == ')';
        if (close > open) {
          --end;
          trimmed = true;
        }
      }
    }
    return end;
  }

  // Bare `www.…`, `http(s)://…`, `ftp://…`, `mailto:…` or `xmpp:…` starting at `pos`:
  // its end, or npos.
  size_t scan_bare_address(size_t pos) const {
    if (!stands_alone(pos)) return kNpos;
    if (starts_with_ci(text_, pos, "mailto:") || starts_with_ci(text_, pos, "xmpp:")) {
      const size_t local = pos + (text_[pos + 4] == ':' ? 5 : 7);
      size_t end = local;
      while (end < text_.size() && is_email_local_byte(text_[end])) ++end;
      if (end == local || end >= text_.size() || text_[end] != '@') return kNpos;
      return scan_email_domain(text_, end + 1);
    }

    size_t scheme = 0;
    if (starts_with_ci(text_, pos, "www.")) scheme = 4;
    else if (starts_with_ci(text_, pos, "http://")) scheme = 7;
    else if (starts_with_ci(text_, pos, "https://")) scheme = 8;
    else if (starts_with_ci(text_, pos, "ftp://")) scheme = 6;
    if (scheme == 0) return kNpos;
    size_t domain = scan_domain(text_, pos + scheme);
    if (domain == kNpos) {
      // `http://host:8080/` has no period in its host but is an address all the same.
      if (scheme == 4) return kNpos;
      domain = pos + scheme;
      while (domain < text_.size() && (is_ascii_alnum(text_[domain]) || text_[domain] == '-')) ++domain;
      if (domain == pos + scheme || (domain < text_.size() && text_[domain] != ':' && text_[domain] != '/')) {
        return kNpos;
      }
    }
    return scan_address_rest(pos, domain);
  }

  // Bare email address with '@' at `at`. Its local part must lie in [lower, at). Returns
  // the end and sets `start`, or returns npos.
  size_t scan_bare_email(size_t at, size_t lower, size_t& start) const {
    size_t local = at;
    while (local > lower && is_email_local_byte(text_[local - 1])) --local;
    if (local == at || !stands_alone(local)) return kNpos;
    const size_t end = scan_email_domain(text_, at + 1);
    if (end == kNpos) return kNpos;
    start = local;
    return end;
  }

  // Whether the run of local-part characters around `pos` is followed by '@' and a
  // domain, and stands on its own: the '_' in `first_last@example.com` is then part
  // of the address rather than an emphasis delimiter. Every position of a run gives
  // the same answer, so the run last looked at is remembered.
  bool within_email_local(size_t pos) {
    if (pos >= email_run_[0] && pos < email_run_[1]) return email_run_[2] != 0;
    size_t end = pos;
    while (end < text_.size() && is_email_local_byte(text_[end])) ++end;
    size_t start = pos;
    while (start > 0 && is_email_local_byte(text_[start - 1])) --start;
    email_run_[0] = start;
    email_run_[1] = end;
    email_run_[2] = end < text_.size() && text_[end] == '@' && scan_email_domain(text_, end + 1) != kNpos &&
                           stands_alone(start);
    return email_run_[2] != 0;
  }

  // Consumes ordinary text from `pos` up to the next special character, picking out
  // bare addresses.
  size_t handle_plain_text(size_t pos) {
    const size_t n = text_.size();
    size_t segment = pos;  // start of the text not emitted yet
    size_t at = pos;
    while (at < n && !is_special(text_[at])) {
      if (options_.gfm) {
        const char c = text_[at];
        size_t start = at;
        size_t end = kNpos;
        uint32_t kind = kAutolinkBare;
        if (c == '@') {
          // The local part may reach back into text that was emitted already, across
          // an '_' that was kept as text for this address.
          const bool adjacent = tail_ != kNone && items_[tail_].type == InlineType::Text && items_[tail_].kind == kItemText &&
                                items_[tail_].end == segment;
          end = scan_bare_email(at, adjacent ? items_[tail_].start : segment, start);
          kind = kAutolinkBareEmail;
        } else if (c == 'w' || c == 'W' || c == 'h' || c == 'H' || c == 'f' || c == 'F' || c == 'm' || c == 'M' ||
                   c == 'x' || c == 'X') {
          end = scan_bare_address(at);
        }
        if (end != kNpos) {
          if (start < segment) {
            // The address takes back what it needs from the trailing text item.
            Item& trail = items_[tail_];
            trail.end = trail.content_end = static_cast<uint32_t>(start);
            if (trail.start == trail.end) {
              const uint32_t previous = trail.prev;
              unlink_item(tail_);
              tail_ = previous;
            }
          } else {
            push_text(static_cast<uint32_t>(segment), static_cast<uint32_t>(start));
          }
          const uint32_t item = add_item(InlineType::Autolink, kItemText, static_cast<uint32_t>(start),
                                         static_cast<uint32_t>(end));
          items_[item].detail = kind;
          append_item(item);
          segment = at = end;
          continue;
        }
      }
      ++at;
    }
    push_text(static_cast<uint32_t>(segment), static_cast<uint32_t>(at));
    return at;
  }

  void scan() {
    const size_t n = text_.size();
    size_t pos = 0;
    while (pos < n) {
      const char c = text_[pos];
      if (overheated_ && (c == '`' || c == '[' || c == ']' || c == '!' || c == '<' || c == '$')) {
        // Too much of this block went into scans that found nothing. The rest is kept
        // as text instead of being searched over and over.
        brackets_.clear();
        push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + 1));
        ++pos;
        continue;
      }
      switch (c) {
        case '\\':
          if (pos + 1 < n && text_[pos + 1] == '\n') {
            append_item(add_item(InlineType::Hardbreak, kItemText, static_cast<uint32_t>(pos),
                                 static_cast<uint32_t>(pos + 2)));
            pos += 2;
          } else if (pos + 1 < n && is_ascii_punctuation(text_[pos + 1])) {
            push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + 2));
            pos += 2;
          } else {
            push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + 1));
            ++pos;
          }
          break;
        case '\n':
          pos = handle_newline(pos);
          break;
        case '`':
          pos = handle_backticks(pos);
          break;
        case '*':
        case '_':
        case '~':
        case '=':
          pos = handle_delim(pos);
          break;
        case '[':
          pos = handle_open_bracket(pos, false);
          break;
        case '!':
          if (pos + 1 < n && text_[pos + 1] == '[') {
            pos = handle_open_bracket(pos, true);
          } else {
            push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + 1));
            ++pos;
          }
          break;
        case ']':
          pos = handle_close_bracket(pos);
          break;
        case '<':
          pos = handle_pointy_bracket(pos);
          break;
        case '&': {
          std::string decoded;
          const size_t used = decode_entity(text_.substr(pos), decoded);
          if (used > 0) {
            push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + used));
            pos += used;
          } else {
            push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + 1));
            ++pos;
          }
          break;
        }
        case '$':
          if (options_.math) {
            pos = handle_math(pos);
            break;
          }
          push_text(static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + 1));
          ++pos;
          break;
        default:
          pos = handle_plain_text(pos);
          break;
      }
    }
  }

  // ---- Emphasis resolution ----

  static size_t openers_bottom_index(const Delimiter& closer) {
    // '*', '_', '~', '=' x (can open, cannot open) x (length mod 3)
    const size_t character = closer.ch == '*' ? 0 : closer.ch == '_' ? 1 : closer.ch == '~' ? 2 : 3;
    return character * 6 + (closer.can_open ? 3 : 0) + closer.orig_length % 3;
  }

  static bool opener_matches(const Delimiter& opener, const Delimiter& closer) {
    if (opener.ch != closer.ch) return false;
    if (opener.ch == '~' || opener.ch == '=') return opener.orig_length == closer.orig_length;
    // If either delimiter can both open and close, the run lengths must not add up to a
    // multiple of three unless both are multiples of three.
    const bool mixed = closer.can_open || opener.can_close;
    return !(mixed && opener.orig_length % 3 != 0 && (opener.orig_length + closer.orig_length) % 3 == 0);
  }

  // Consumes matching delimiters and wraps what lies between them. Returns the
  // delimiter to continue with.
  uint32_t insert_emphasis(uint32_t opener_index, uint32_t closer_index) {
    const uint32_t opener_item = delims_[opener_index].item;
    const uint32_t closer_item = delims_[closer_index].item;
    const char ch = delims_[opener_index].ch;
    uint32_t use = (delims_[closer_index].length >= 2 && delims_[opener_index].length >= 2) ? 2 : 1;
    if (ch == '~' || ch == '=') use = delims_[opener_index].length;

    const InlineType type = ch == '~' ? InlineType::Strikethrough
                          : ch == '=' ? InlineType::Highlight
                                      : (use == 2 ? InlineType::Strong : InlineType::Emphasis);
    const uint32_t open_start = items_[opener_item].end - use;
    const uint32_t close_end = items_[closer_item].start + use;
    // A matching pair never sits right next to each other (equal characters would have
    // formed one run), but be safe: then the node simply has no content.
    const uint32_t first = items_[opener_item].next != closer_item ? items_[opener_item].next : kNone;
    const uint32_t last = first == kNone ? kNone : items_[closer_item].prev;

    const uint32_t node = add_item(type, kItemText, open_start, close_end);
    items_[node].open_start = open_start;
    items_[node].open_end = open_start + use;
    items_[node].close_start = close_end - use;
    items_[node].close_end = close_end;
    items_[node].content_start = first != kNone ? items_[first].start : open_start + use;
    items_[node].content_end = last != kNone ? items_[last].end : close_end - use;

    // Delimiters in between never matched; their text stays as literal characters.
    for (uint32_t d = delims_[closer_index].prev; d != kNone && d != opener_index;) {
      const uint32_t previous = delims_[d].prev;
      remove_delimiter(d);
      d = previous;
    }

    if (first != kNone) detach_run(first, last);
    items_[node].first_child = first;
    items_[node].last_child = last;
    items_[node].prev = opener_item;
    items_[node].next = closer_item;
    items_[opener_item].next = node;
    items_[closer_item].prev = node;

    delims_[opener_index].length -= use;
    items_[opener_item].end -= use;
    delims_[closer_index].length -= use;
    items_[closer_item].start += use;

    uint32_t next = closer_index;
    if (delims_[opener_index].length == 0) {
      unlink_item(opener_item);
      remove_delimiter(opener_index);
    }
    if (delims_[closer_index].length == 0) {
      next = delims_[closer_index].next;
      unlink_item(closer_item);
      remove_delimiter(closer_index);
    }
    return next;
  }

  void process_emphasis(uint32_t stack_bottom) {
    if (first_delim_ == kNone && brackets_.empty()) return;

    uint32_t closer = last_delim_;
    while (closer != kNone && delims_[closer].prev != stack_bottom) closer = delims_[closer].prev;

    uint32_t openers_bottom[24];
    for (size_t i = 0; i < 24; ++i) openers_bottom[i] = stack_bottom;

    while (closer != kNone) {
      if (!delims_[closer].can_close) {
        closer = delims_[closer].next;
        continue;
      }
      const size_t slot = openers_bottom_index(delims_[closer]);
      uint32_t opener = delims_[closer].prev;
      bool found = false;
      while (opener != kNone && opener != stack_bottom && opener != openers_bottom[slot]) {
        if (delims_[opener].can_open && opener_matches(delims_[opener], delims_[closer])) {
          found = true;
          break;
        }
        opener = delims_[opener].prev;
      }
      const uint32_t old_closer = closer;
      if (found) {
        closer = insert_emphasis(opener, closer);
      } else {
        closer = delims_[closer].next;
        // Nothing before this can pair with later closers of the same kind.
        openers_bottom[slot] = delims_[old_closer].prev;
        if (!delims_[old_closer].can_open) remove_delimiter(old_closer);
      }
    }

    // Everything left over is literal text.
    while (last_delim_ != kNone && last_delim_ != stack_bottom) remove_delimiter(last_delim_);

    // Brackets opened after `stack_bottom` (inside a link) did not become links.
    while (!brackets_.empty() && brackets_.back().previous_delim != stack_bottom) brackets_.pop_back();
  }

  // ---- Emitting the final tree ----

  uint32_t offset(uint32_t value) const { return value == kNone ? kNone : value + static_cast<uint32_t>(base_); }

  // Copies one item into the output; its children are visited by emit_all().
  uint32_t emit_node(uint32_t index, uint32_t parent) {
    const Item& item = items_[index];
    out_.push_back(InlineNode());
    InlineNode& node = out_.back();
    node.type = item.type;
    node.by_reference = item.by_reference;
    node.parent = parent;
    node.start = offset(item.start);
    node.end = offset(item.end);
    node.content_start = offset(item.content_start);
    node.content_end = offset(item.content_end);
    node.open_start = offset(item.open_start);
    node.open_end = offset(item.open_end);
    node.close_start = offset(item.close_start);
    node.close_end = offset(item.close_end);
    node.dest_start = offset(item.dest_start);
    node.dest_end = offset(item.dest_end);
    node.title_start = offset(item.title_start);
    node.title_end = offset(item.title_end);
    node.label_start = offset(item.label_start);
    node.label_end = offset(item.label_end);
    node.delimiter_length = item.detail;
    return static_cast<uint32_t>(out_.size() - 1);
  }

  // Explicit stack: nesting in the source is unbounded, recursion is not an option.
  void emit_all() {
    struct ListFrame {
      uint32_t next_item;
      uint32_t parent;
      uint32_t first;
      uint32_t prev;
    };
    std::vector<ListFrame> stack;
    stack.push_back(ListFrame{head_, kNone, kNone, kNone});
    while (!stack.empty()) {
      ListFrame& frame = stack.back();
      if (frame.next_item == kNone) {
        if (frame.parent != kNone) {
          out_[frame.parent].first_child = frame.first;
          out_[frame.parent].last_child = frame.prev;
        }
        stack.pop_back();
        continue;
      }
      const uint32_t index = frame.next_item;
      frame.next_item = items_[index].next;
      if (items_[index].removed) continue;
      const uint32_t self = emit_node(index, frame.parent);
      if (frame.first == kNone) {
        frame.first = self;
      } else {
        out_[frame.prev].next = self;
        out_[self].prev = frame.prev;
      }
      frame.prev = self;
      if (items_[index].first_child != kNone) {
        stack.push_back(ListFrame{items_[index].first_child, self, kNone, kNone});
      }
    }
  }

  static constexpr size_t kMaxBracketDepth = 256;

  // Characters looked at by scans that may run far ahead without finding what they
  // search for (a code span's closer, a comment's end, a math closer, a link's closing
  // parenthesis). Every successful scan is paid for by the text it consumes, so an
  // ordinary block stays far below the budget however long it is. Only a block built to
  // rescans reaches it, and then the rest of the block is rendered as plain text.
  void charge(size_t scanned) {
    work_ += scanned;
    if (work_ > 32 * text_.size() + (size_t{1} << 20)) overheated_ = true;
  }

  size_t work_ = 0;
  bool overheated_ = false;
  size_t email_run_[3] = {0, 0, 0};  // [start, end) of the run and whether it is an address

  Document& doc_;
  const ParseOptions& options_;
  std::string_view text_;
  size_t base_;
  std::vector<InlineNode>& out_;

  std::vector<Item> items_;
  uint32_t head_ = kNone;
  uint32_t tail_ = kNone;
  std::vector<Delimiter> delims_;
  uint32_t first_delim_ = kNone;
  uint32_t last_delim_ = kNone;
  std::vector<Bracket> brackets_;
};

// ---- Link reference definitions ----

// Destination of a link reference definition at `pos`. Returns its end.
size_t scan_definition_destination(std::string_view text, size_t pos, size_t& start, size_t& end) {
  if (pos >= text.size()) return kNpos;
  if (text[pos] == '<') {
    size_t p = pos + 1;
    while (p < text.size()) {
      const char c = text[p];
      if (c == '>') {
        start = pos + 1;
        end = p;
        return p + 1;
      }
      if (c == '\n' || c == '<') return kNpos;
      p += (c == '\\' && p + 1 < text.size() && is_ascii_punctuation(text[p + 1])) ? 2 : 1;
    }
    return kNpos;
  }
  size_t depth = 0;
  size_t p = pos;
  while (p < text.size()) {
    const char c = text[p];
    if (c == '\\' && p + 1 < text.size() && is_ascii_punctuation(text[p + 1])) {
      p += 2;
      continue;
    }
    if (c == '(') {
      ++depth;
    } else if (c == ')') {
      if (depth == 0) break;
      --depth;
    } else if (is_html_space(c)) {
      break;
    }
    ++p;
  }
  if (p == pos || depth != 0) return kNpos;
  start = pos;
  end = p;
  return p;
}

size_t scan_definition_title(std::string_view text, size_t pos, size_t& start, size_t& end) {
  if (pos >= text.size()) return kNpos;
  const char open = text[pos];
  const char close = open == '(' ? ')' : open;
  if (open != '"' && open != '\'' && open != '(') return kNpos;
  size_t p = pos + 1;
  while (p < text.size()) {
    const char c = text[p];
    if (c == close) {
      start = pos + 1;
      end = p;
      return p + 1;
    }
    p += (c == '\\' && p + 1 < text.size() && is_ascii_punctuation(text[p + 1])) ? 2 : 1;
  }
  return kNpos;
}

}  // namespace

size_t parse_link_definition(std::string_view text, size_t pos, std::string& label, LinkDef& def) {
  const size_t n = text.size();
  size_t p = pos;
  size_t indent = 0;
  while (p < n && text[p] == ' ' && indent < 4) {
    ++p;
    ++indent;
  }
  if (indent > 3 || p >= n || text[p] != '[') return kNpos;
  ++p;

  const size_t label_start = p;
  bool nonblank = false;
  while (p < n && text[p] != ']') {
    const char c = text[p];
    if (c == '[' || (c == '\n' && p + 1 < n && text[p + 1] == '\n')) return kNpos;
    if (c == '\\' && p + 1 < n && is_ascii_punctuation(text[p + 1])) {
      p += 2;
      nonblank = true;
      continue;
    }
    if (c == '`') {
      size_t content_start = 0;
      size_t content_end = 0;
      const size_t span_end = find_code_span(text, p, content_start, content_end);
      p = span_end == kNpos ? p + backtick_run(text, p) : span_end;
      nonblank = true;
      continue;
    }
    nonblank = nonblank || !is_html_space(c);
    ++p;
  }
  if (p >= n || !nonblank || p - label_start > kMaxLinkLabel || text[p + 1] != ':') return kNpos;
  const std::string normalized = normalize_label(text.substr(label_start, p - label_start));
  p += 2;

  // Optional whitespace, at most one line ending.
  size_t newlines = 0;
  while (p < n && (text[p] == ' ' || text[p] == '\t' || text[p] == '\n')) {
    newlines += text[p] == '\n';
    if (newlines > 1) return kNpos;
    ++p;
  }

  size_t dest_from = 0;
  size_t dest_to = 0;
  const size_t dest_end_pos = scan_definition_destination(text, p, dest_from, dest_to);
  if (dest_end_pos == kNpos) return kNpos;

  // Without a title the definition ends with the destination. A title that never
  // closes takes the whole definition down with it.
  size_t end = dest_end_pos;
  size_t title_from = 0;
  size_t title_to = 0;
  bool has_title = false;
  const auto is_title_start = [&](size_t at_pos) {
    return at_pos < n && (text[at_pos] == '"' || text[at_pos] == '\'' || text[at_pos] == '(');
  };
  const auto line_ends_after = [&](size_t at_pos) {
    while (at_pos < n && (text[at_pos] == ' ' || text[at_pos] == '\t')) ++at_pos;
    return at_pos >= n || text[at_pos] == '\n';
  };

  size_t after_dest = dest_end_pos;
  while (after_dest < n && (text[after_dest] == ' ' || text[after_dest] == '\t')) ++after_dest;
  if (after_dest >= n) {
    // The destination ends the text.
  } else if (text[after_dest] == '\n') {
    // The destination ends its line; the title may follow on the next one.
    ++after_dest;
    while (after_dest < n && (text[after_dest] == ' ' || text[after_dest] == '\t')) ++after_dest;
    if (after_dest < n && text[after_dest] != '\n' && is_title_start(after_dest)) {
      const size_t title_end_pos = scan_definition_title(text, after_dest, title_from, title_to);
      if (title_end_pos == kNpos) return kNpos;
      // Text after the title on that line leaves it plain text and the definition
      // without a title.
      if (line_ends_after(title_end_pos)) {
        end = title_end_pos;
        has_title = true;
      }
    }
  } else {
    // Something shares the destination's line: then it has to be a complete title,
    // separated from the destination by whitespace.
    if (after_dest == dest_end_pos || !is_title_start(after_dest)) return kNpos;
    const size_t title_end_pos = scan_definition_title(text, after_dest, title_from, title_to);
    if (title_end_pos == kNpos || !line_ends_after(title_end_pos)) return kNpos;
    end = title_end_pos;
    has_title = true;
  }

  label = normalized;
  def.destination = decode_plain(text.substr(dest_from, dest_to - dest_from));
  def.title = has_title ? decode_plain(text.substr(title_from, title_to - title_from)) : std::string();
  return end;
}

void parse_inlines(Document& doc, Block& block) {
  if (block.type == BlockType::Table) {
    for (size_t r = 0; r < block.rows.size(); ++r) {
      TableRow& row = block.rows[r];
      if (row.delimiter) continue;
      const std::string_view line = doc.line(block.line_start + r);
      for (TableCell& cell : row.cells) {
        const uint32_t root = static_cast<uint32_t>(block.inlines.size());
        InlineParser(doc, doc.options, line.substr(cell.start, cell.end - cell.start), cell.start, block.inlines).run();
        // An empty cell owns no nodes; it must not point into the next cell's.
        cell.inline_root = block.inlines.size() == root ? kNone : root;
      }
    }
    return;
  }
  if (block.type != BlockType::Paragraph && block.type != BlockType::Heading) {
    return;
  }

  const std::string text = doc.content(block);
  size_t start = 0;
  const bool has_definitions = block.defs_end > 0 && (block.type == BlockType::Paragraph || block.type == BlockType::Heading);
  if (has_definitions) {
    // Link reference definitions stay as one raw run; the editor shows them as written.
    InlineNode definitions;
    definitions.type = InlineType::Literal;
    definitions.end = block.defs_end;
    definitions.content_end = block.defs_end;
    block.inlines.push_back(definitions);
    start = block.defs_end;
    while (start < text.size() && is_html_space(text[start])) ++start;
  }
  size_t end = text.size();
  while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
  if (start < end) {
    InlineParser(doc, doc.options, std::string_view(text).substr(start, end - start), start, block.inlines).run();
    if (has_definitions && block.inlines.size() > 1) {
      block.inlines[0].next = 1;
      block.inlines[1].prev = 0;
    }
  }
  block.inline_root = block.inlines.empty() ? kNone : 0;
}

}  // namespace zmora::md
