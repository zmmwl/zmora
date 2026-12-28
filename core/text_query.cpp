#include "text_query.h"

#include "md_parse_impl.h"
#include "md_view.h"
#include "utf8.h"

namespace zmora {

namespace {

bool is_unspaced(uint32_t cp) {
  return (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) ||
         (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF66 && cp <= 0xFF9D);
}

bool is_space(uint32_t cp) {
  return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || (cp >= 0x80 && md::is_unicode_whitespace(cp));
}

bool is_word_char(uint32_t cp) {
  if (cp < 0x80) return is_ascii_alnum(static_cast<char>(cp)) || cp == '_';
  return !is_space(cp) && !is_unspaced(cp) && !md::is_unicode_punctuation(cp);
}

bool is_ascii_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

uint32_t char_at(std::string_view text, size_t at) {
  size_t length = 0;
  return utf8_decode(text.substr(at), length);
}

// Whether byte `at` is the start of a character: not inside one.
bool on_character(std::string_view line, size_t at) {
  return at >= line.size() || (static_cast<unsigned char>(line[at]) & 0xC0) != 0x80;
}

bool matches_at(std::string_view line, size_t at, std::string_view query, bool match_case) {
  if (match_case) return line.compare(at, query.size(), query) == 0;
  for (size_t i = 0; i < query.size(); ++i) {
    if (ascii_lower(line[at + i]) != ascii_lower(query[i])) return false;
  }
  return true;
}

// Next match in the line from byte `from`; npos when there is none.
size_t find_in_line(std::string_view line, size_t from, std::string_view query, const SearchOptions& options) {
  if (query.empty() || from > line.size() || query.size() > line.size()) return std::string_view::npos;
  // The first character is looked for on its own, which keeps the scan cheap.
  const bool fold = !options.match_case && is_ascii_letter(query[0]);
  const char low = ascii_lower(query[0]);
  const char other = static_cast<char>(low >= 'a' && low <= 'z' ? low - 'a' + 'A' : low);
  for (size_t at = from; at + query.size() <= line.size(); ++at) {
    const char c = line[at];
    if (fold ? (c != low && c != other) : c != query[0]) continue;
    const size_t end = at + query.size();
    if (!on_character(line, at) || !on_character(line, end) || !matches_at(line, at, query, options.match_case)) continue;
    if (options.whole_word) {
      if (at > 0 && is_word_char(char_at(line, utf8_prev(line, at)))) continue;
      if (end < line.size() && is_word_char(char_at(line, end))) continue;
    }
    return at;
  }
  return std::string_view::npos;
}

// Words of `text`[from, to) as the block shows it: the syntax of inline constructs is
// left out. `first` is the first inline node of that range, kNone when it has none.
size_t shown_words(const Block& block, std::string_view text, uint32_t first, uint32_t from, uint32_t to) {
  if (first == kNone || from >= to) return 0;
  const BlockView view = make_block_view(text, block.inlines, first, from, to, kNone);
  return count_words(view.text);
}

void count_block(const Document& document, const Block& block, size_t& words) {
  switch (block.type) {
    case BlockType::Paragraph:
    case BlockType::Heading: {
      const std::string content = document.content(block);
      words += shown_words(block, content, block.inline_root, 0, static_cast<uint32_t>(content.size()));
      break;
    }
    case BlockType::CodeBlock:
    case BlockType::MathBlock:
    case BlockType::HtmlBlock:
    case BlockType::FrontMatter:
      words += count_words(document.content(block));
      break;
    case BlockType::Table:
      for (size_t r = 0; r < block.rows.size(); ++r) {
        const TableRow& row = block.rows[r];
        if (row.delimiter) continue;
        const std::string_view line = document.line(block.line_start + r);
        for (const TableCell& cell : row.cells) words += shown_words(block, line, cell.inline_root, cell.start, cell.end);
      }
      break;
    default:
      for (const Block* child = block.first_child; child; child = child->next) count_block(document, *child, words);
      break;
  }
}

}  // namespace

size_t count_words(std::string_view text) {
  size_t words = 0;
  bool in_word = false;
  size_t at = 0;
  while (at < text.size()) {
    size_t length = 0;
    const uint32_t cp = utf8_decode(text.substr(at), length);
    at += length == 0 ? 1 : length;
    if (is_unspaced(cp)) {
      ++words;
      in_word = false;
    } else if (is_space(cp) || !is_word_char(cp)) {
      in_word = false;
    } else if (!in_word) {
      ++words;
      in_word = true;
    }
  }
  return words;
}

size_t count_words(const Document& document) {
  size_t words = 0;
  for (const Block* child = document.root->first_child; child; child = child->next) count_block(document, *child, words);
  return words;
}

bool find_text(const TextBuffer& buffer, std::string_view query, const SearchOptions& options, TextPos from, SearchHit* hit) {
  const size_t lines = buffer.line_count();
  for (size_t line = std::min(from.line, lines - 1); line < lines; ++line) {
    const std::string_view text = buffer.line(line);
    const size_t at = find_in_line(text, line == from.line ? std::min(from.col, text.size()) : 0, query, options);
    if (at == std::string_view::npos) continue;
    *hit = SearchHit{TextPos(line, at), TextPos(line, at + query.size())};
    return true;
  }
  return false;
}

bool find_text_back(const TextBuffer& buffer, std::string_view query, const SearchOptions& options, TextPos before, SearchHit* hit) {
  const size_t lines = buffer.line_count();
  for (size_t line = std::min(before.line, lines - 1) + 1; line-- > 0;) {
    const std::string_view text = buffer.line(line);
    const size_t upto = line == before.line ? std::min(before.col, text.size()) : text.size();
    size_t last = std::string_view::npos;
    for (size_t at = find_in_line(text, 0, query, options); at != std::string_view::npos && at + query.size() <= upto;
         at = find_in_line(text, at + 1, query, options)) {
      last = at;
    }
    if (last == std::string_view::npos) continue;
    *hit = SearchHit{TextPos(line, last), TextPos(line, last + query.size())};
    return true;
  }
  return false;
}

std::vector<SearchHit> find_all(const TextBuffer& buffer, std::string_view query, const SearchOptions& options, size_t limit) {
  std::vector<SearchHit> hits;
  for (size_t line = 0; line < buffer.line_count() && hits.size() < limit; ++line) {
    const std::string_view text = buffer.line(line);
    for (size_t at = find_in_line(text, 0, query, options); at != std::string_view::npos && hits.size() < limit;
         at = find_in_line(text, at + query.size(), query, options)) {
      hits.push_back(SearchHit{TextPos(line, at), TextPos(line, at + query.size())});
    }
  }
  return hits;
}

}  // namespace zmora
