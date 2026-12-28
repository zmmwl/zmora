#include <algorithm>
#include <cstring>

#include "md_parse_impl.h"
#include "utf8.h"

namespace zmora::md {
namespace {

constexpr size_t kNpos = std::string::npos;

struct NamedEntity {
  const char* name;
  const char* text;
};

struct CaseFold {
  uint32_t cp;
  const char* folded;
};

#include "entities.inc"
#include "unicode_tables.inc"

bool in_ranges(uint32_t cp, const uint32_t (*ranges)[2], size_t count) {
  size_t low = 0;
  size_t high = count;
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (cp < ranges[middle][0]) {
      high = middle;
    } else if (cp > ranges[middle][1]) {
      low = middle + 1;
    } else {
      return true;
    }
  }
  return false;
}

bool is_ascii_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool is_html_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool starts_with_ci(std::string_view text, size_t pos, std::string_view prefix) {
  if (pos + prefix.size() > text.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (ascii_lower(text[pos + i]) != ascii_lower(prefix[i])) return false;
  }
  return true;
}

bool contains_ci(std::string_view text, std::string_view needle) {
  if (needle.size() > text.size()) return false;
  for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
    if (starts_with_ci(text, i, needle)) return true;
  }
  return false;
}

const char* lookup_entity(std::string_view name) {
  size_t low = 0;
  size_t high = kEntityCount;
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    const int order = name.compare(kEntities[middle].name);
    if (order == 0) return kEntities[middle].text;
    if (order < 0) {
      high = middle;
    } else {
      low = middle + 1;
    }
  }
  return nullptr;
}

int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void append_folded(uint32_t cp, std::string& out) {
  size_t low = 0;
  size_t high = kCaseFoldCount;
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (kCaseFold[middle].cp < cp) {
      low = middle + 1;
    } else if (kCaseFold[middle].cp > cp) {
      high = middle;
    } else {
      out.append(kCaseFold[middle].folded);
      return;
    }
  }
  utf8_encode(cp, out);
}

// End of a tag name starting at `pos`, or `pos` when there is none.
size_t scan_tag_name(std::string_view text, size_t pos) {
  if (pos >= text.size() || !is_ascii_letter(text[pos])) return pos;
  ++pos;
  while (pos < text.size() && (is_ascii_alnum(text[pos]) || text[pos] == '-')) ++pos;
  return pos;
}

// `reached`, where given, is raised to the farthest position a scan looked at, so that a
// caller can tell a short-lived attempt from one that ran through the rest of the text.
static void saw(size_t* reached, size_t position) {
  if (reached && position > *reached) *reached = position;
}

// End of an attribute value starting at `pos`, or npos when it is not a value. A quoted
// value may hold anything, whitespace and angle brackets included.
size_t scan_attribute_value(std::string_view text, size_t pos, size_t* reached) {
  if (pos >= text.size()) return kNpos;
  const char quote = text[pos];
  if (quote == '\'' || quote == '"') {
    const size_t end = text.find(quote, pos + 1);
    saw(reached, end == kNpos ? text.size() : end + 1);
    return end == kNpos ? kNpos : end + 1;
  }
  const size_t start = pos;
  while (pos < text.size()) {
    const char c = text[pos];
    if (is_html_space(c) || c == '"' || c == '\'' || c == '=' || c == '<' || c == '>' || c == '`') break;
    ++pos;
  }
  return pos > start ? pos : kNpos;
}

// End of the attribute starting at `pos` (a name and an optional value). Returns `pos`
// when there is no attribute and npos when the attribute is malformed.
size_t scan_attribute(std::string_view text, size_t pos, size_t* reached) {
  if (pos >= text.size()) return pos;
  const char first = text[pos];
  if (!is_ascii_letter(first) && first != '_' && first != ':') return pos;
  ++pos;
  while (pos < text.size() &&
         (is_ascii_alnum(text[pos]) || text[pos] == '_' || text[pos] == '.' || text[pos] == ':' || text[pos] == '-')) {
    ++pos;
  }
  size_t probe = pos;
  while (probe < text.size() && is_html_space(text[probe])) ++probe;
  if (probe < text.size() && text[probe] == '=') {
    ++probe;
    while (probe < text.size() && is_html_space(text[probe])) ++probe;
    const size_t end = scan_attribute_value(text, probe, reached);
    return end == kNpos ? kNpos : end;
  }
  return pos;
}

size_t scan_html_comment(std::string_view text, size_t pos) {
  if (!starts_with_ci(text, pos, "<!--")) return kNpos;
  // Empty comments.
  if (starts_with_ci(text, pos, "<!-->")) return pos + 5;
  if (starts_with_ci(text, pos, "<!--->")) return pos + 6;
  const size_t body = pos + 4;
  if (body < text.size() && (text[body] == '>' || starts_with_ci(text, body, "->"))) return kNpos;
  // The first "-->" closes the comment; "--" on its own is ordinary comment text.
  const size_t closer = text.find("-->", body);
  return closer == kNpos ? kNpos : closer + 3;
}

size_t scan_html_processing_instruction(std::string_view text, size_t pos) {
  if (!starts_with_ci(text, pos, "<?")) return kNpos;
  const size_t end = text.find("?>", pos + 2);
  return end == kNpos ? kNpos : end + 2;
}

size_t scan_html_cdata(std::string_view text, size_t pos) {
  if (!starts_with_ci(text, pos, "<![CDATA[")) return kNpos;
  const size_t end = text.find("]]>", pos + 9);
  return end == kNpos ? kNpos : end + 3;
}

size_t scan_html_declaration(std::string_view text, size_t pos) {
  if (pos + 2 >= text.size() || text[pos] != '<' || text[pos + 1] != '!' || !is_ascii_letter(text[pos + 2])) {
    return kNpos;
  }
  const size_t end = text.find('>', pos + 2);
  return end == kNpos ? kNpos : end + 1;
}

bool is_blank_line(std::string_view line) {
  for (const char c : line) {
    if (!is_html_space(c)) return false;
  }
  return true;
}

// Tag names that start a type 6 HTML block.
bool is_type6_tag(std::string_view name) {
  static const char* const kTags[] = {
      "address", "article", "aside", "base", "basefont", "blockquote", "body", "caption", "center", "col",
      "colgroup", "dd", "details", "dialog", "dir", "div", "dl", "dt", "fieldset", "figcaption", "figure",
      "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header", "hr",
      "html", "iframe", "legend", "li", "link", "main", "menu", "menuitem", "nav", "noframes", "ol",
      "optgroup", "option", "p", "param", "search", "section", "summary", "table", "tbody", "td", "tfoot",
      "th", "thead", "title", "tr", "track", "ul",
  };
  for (const char* tag : kTags) {
    if (name == tag) return true;
  }
  return false;
}

}  // namespace

bool is_ascii_punctuation(char c) {
  return (c >= 0x21 && c <= 0x2F) || (c >= 0x3A && c <= 0x40) || (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E);
}

bool is_unicode_punctuation(uint32_t cp) { return in_ranges(cp, kPunctuationRanges, kPunctuationRangesCount); }
bool is_unicode_whitespace(uint32_t cp) { return in_ranges(cp, kWhitespaceRanges, kWhitespaceRangesCount); }

size_t decode_entity(std::string_view text, std::string& out) {
  if (text.size() < 3 || text[0] != '&') return 0;
  size_t pos = 1;
  if (text[pos] == '#') {
    ++pos;
    bool hex = false;
    if (text[pos] == 'x' || text[pos] == 'X') {
      hex = true;
      ++pos;
    }
    const size_t limit = hex ? 6 : 7;
    uint32_t cp = 0;
    size_t digits = 0;
    while (pos < text.size() && digits < limit) {
      const int value = hex ? hex_value(text[pos]) : (text[pos] >= '0' && text[pos] <= '9' ? text[pos] - '0' : -1);
      if (value < 0) break;
      cp = cp * (hex ? 16 : 10) + static_cast<uint32_t>(value);
      ++digits;
      ++pos;
    }
    if (digits == 0 || pos >= text.size() || text[pos] != ';') return 0;
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    utf8_encode(cp, out);
    return pos + 1;
  }

  const size_t name_start = pos;
  if (!is_ascii_letter(text[pos])) return 0;
  ++pos;
  while (pos < text.size() && is_ascii_alnum(text[pos]) && pos - name_start < 32) ++pos;
  if (pos >= text.size() || text[pos] != ';') return 0;
  const char* replacement = lookup_entity(text.substr(name_start, pos - name_start));
  if (!replacement) return 0;
  out.append(replacement);
  return pos + 1;
}

std::string unescape_backslashes(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size() && is_ascii_punctuation(text[i + 1])) ++i;
    out.push_back(text[i]);
  }
  return out;
}

std::string decode_plain(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '\\' && i + 1 < text.size() && is_ascii_punctuation(text[i + 1])) {
      out.push_back(text[i + 1]);
      i += 2;
    } else if (text[i] == '&') {
      const size_t used = decode_entity(text.substr(i), out);
      i += used ? used : 1;
      if (!used) out.push_back('&');
    } else {
      out.push_back(text[i]);
      ++i;
    }
  }
  return out;
}

// Labels are only folded and whitespace-collapsed; backslash escapes stay as written on both
// the defining and the using side, so `[foo\!]` and `[foo!]` name different labels.
std::string normalize_label(std::string_view label) {
  std::string out;
  size_t i = 0;
  while (i < label.size()) {
    if (label[i] == '&') {
      std::string decoded;
      const size_t used = decode_entity(label.substr(i), decoded);
      if (used) {
        i += used;
        size_t j = 0;
        while (j < decoded.size()) {
          size_t length = 0;
          const uint32_t cp = utf8_decode(std::string_view(decoded).substr(j), length);
          j += length;
          if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
          } else {
            append_folded(cp, out);
          }
        }
        continue;
      }
    }
    size_t length = 0;
    const uint32_t cp = utf8_decode(label.substr(i), length);
    i += length ? length : 1;
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' || cp == '\v') {
      if (!out.empty() && out.back() != ' ') out.push_back(' ');
    } else {
      append_folded(cp, out);
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

size_t scan_html_tag(std::string_view text, size_t pos, size_t* reached) {
  if (pos >= text.size() || text[pos] != '<') return kNpos;
  size_t p = pos + 1;
  bool closing = false;
  if (p < text.size() && text[p] == '/') {
    closing = true;
    ++p;
  }
  const size_t name_end = scan_tag_name(text, p);
  if (name_end == p) return kNpos;
  p = name_end;
  if (closing) {
    while (p < text.size() && is_html_space(text[p])) ++p;
    return p < text.size() && text[p] == '>' ? p + 1 : kNpos;
  }
  for (;;) {
    const size_t before_space = p;
    while (p < text.size() && is_html_space(text[p])) ++p;
    if (p >= text.size()) return kNpos;
    if (text[p] == '>') return p + 1;
    if (text[p] == '/') return p + 1 < text.size() && text[p + 1] == '>' ? p + 2 : kNpos;
    if (p == before_space) return kNpos;  // an attribute must follow whitespace
    const size_t end = scan_attribute(text, p, reached);
    if (end == p || end == kNpos) return kNpos;
    p = end;
  }
}

size_t scan_html_raw(std::string_view text, size_t pos, size_t* reached) {
  size_t end;
  // Of these only a tag can fail after looking at little; the others scan to their
  // closing string, or to the end of the text when there is none.
  if ((end = scan_html_comment(text, pos)) != kNpos) return end;
  if ((end = scan_html_processing_instruction(text, pos)) != kNpos) return end;
  if ((end = scan_html_cdata(text, pos)) != kNpos) return end;
  if ((end = scan_html_declaration(text, pos)) != kNpos) return end;
  return scan_html_tag(text, pos, reached);
}

size_t scan_autolink(std::string_view text, size_t pos, bool& email, size_t* reached) {
  email = false;
  if (pos >= text.size() || text[pos] != '<') return kNpos;
  size_t p = pos + 1;
  if (p >= text.size() || !is_ascii_letter(text[p])) return kNpos;

  // URI: a scheme of 2 to 32 letters, digits, '+', '-' and '.', a colon, then anything
  // up to '>' that is neither whitespace nor '<'.
  const size_t scheme_limit = std::min(text.size(), p + 33);
  size_t scheme_end = p + 1;
  while (scheme_end < scheme_limit && (is_ascii_alnum(text[scheme_end]) || text[scheme_end] == '+' ||
                                       text[scheme_end] == '-' || text[scheme_end] == '.')) {
    ++scheme_end;
  }
  if (scheme_end - p >= 2 && scheme_end < text.size() && text[scheme_end] == ':') {
    // The body is whatever leads up to '>', stopped short by whitespace or '<'.
    size_t i = scheme_end + 1;
    while (i < text.size()) {
      const unsigned char c = static_cast<unsigned char>(text[i]);
      if (c == '>') return i > scheme_end + 1 ? i + 1 : kNpos;
      if (c == '<' || is_unicode_whitespace(c)) break;
      ++i;
    }
    saw(reached, i);
  }

  // Email: local@domain, with labels of letters, digits and hyphens.
  size_t at = p;
  while (at < text.size() && text[at] != '@' && text[at] != '>' && text[at] != '<' && !is_html_space(text[at])) ++at;
  saw(reached, at);
  if (at == p || at >= text.size() || text[at] != '@') return kNpos;
  for (size_t i = p; i < at; ++i) {
    const char c = text[i];
    if (!(is_ascii_alnum(c) || std::strchr(".!#$%&'*+/=?^_`{|}~-", c))) return kNpos;
  }
  size_t i = at + 1;
  for (;;) {
    // One domain label: starts with a letter or digit, may contain hyphens, at most 63 characters.
    if (i >= text.size() || !is_ascii_alnum(text[i])) return kNpos;
    const size_t label_start = i;
    while (i < text.size() && (is_ascii_alnum(text[i]) || text[i] == '-')) ++i;
    if (i - label_start > 63 || text[i - 1] == '-') return kNpos;
    if (i < text.size() && text[i] == '>') {
      email = true;
      return i + 1;
    }
    if (i >= text.size() || text[i] != '.') return kNpos;
    ++i;
  }
}

int html_block_start_type(std::string_view line, size_t pos, bool allow_type7) {
  if (pos >= line.size() || line[pos] != '<') return 0;

  if (starts_with_ci(line, pos, "<script") || starts_with_ci(line, pos, "<pre") || starts_with_ci(line, pos, "<style") ||
      starts_with_ci(line, pos, "<textarea")) {
    return 1;
  }
  if (starts_with_ci(line, pos, "<!--")) return 2;
  if (starts_with_ci(line, pos, "<?")) return 3;
  if (starts_with_ci(line, pos, "<![CDATA[")) return 5;
  if (pos + 2 < line.size() && line[pos + 1] == '!' && is_ascii_letter(line[pos + 2])) return 4;

  size_t name_pos = pos + 1;
  if (name_pos < line.size() && line[name_pos] == '/') ++name_pos;
  const size_t name_end = scan_tag_name(line, name_pos);
  if (name_end == name_pos) return 0;

  if (allow_type7) {
    std::string name(line.substr(name_pos, name_end - name_pos));
    for (char& c : name) c = ascii_lower(c);
    if (name != "script" && name != "style" && name != "pre" && name != "textarea") {
      const size_t tag_end = scan_html_tag(line, pos);
      if (tag_end != kNpos && is_blank_line(line.substr(tag_end))) return 7;
    }
  }

  std::string name(line.substr(name_pos, name_end - name_pos));
  for (char& c : name) c = ascii_lower(c);
  if (!is_type6_tag(name)) return 0;
  if (name_end >= line.size()) return 6;
  const char next = line[name_end];
  if (is_html_space(next) || next == '>') return 6;
  if (next == '/' && name_end + 1 < line.size() && line[name_end + 1] == '>') return 6;
  // A line ending in "-->" also opens a type 6 block.
  const size_t comment_end = line.rfind("-->");
  return comment_end != kNpos && comment_end + 3 == line.size() ? 6 : 0;
}

bool html_block_ends(int type, std::string_view line) {
  switch (type) {
    case 1:
      return contains_ci(line, "</script>") || contains_ci(line, "</pre>") || contains_ci(line, "</style>") ||
             contains_ci(line, "</textarea>");
    case 2:
      return line.find("-->") != kNpos;
    case 3:
      return line.find("?>") != kNpos;
    case 4:
      return line.find('>') != kNpos;
    case 5:
      return line.find("]]>") != kNpos;
    default:
      return is_blank_line(line);
  }
}

size_t backtick_run(std::string_view text, size_t pos) {
  size_t end = pos;
  while (end < text.size() && text[end] == '`') ++end;
  return end - pos;
}

size_t find_code_span(std::string_view text, size_t pos, size_t& content_start, size_t& content_end) {
  const size_t opener = backtick_run(text, pos);
  size_t search = pos + opener;
  while (search < text.size()) {
    if (text[search] != '`') {
      ++search;
      continue;
    }
    const size_t closer = backtick_run(text, search);
    if (closer == opener) {
      content_start = pos + opener;
      content_end = search;
      return search + closer;
    }
    search += closer;
  }
  return kNpos;
}

}  // namespace zmora::md
