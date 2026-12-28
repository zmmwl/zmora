#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "md_ast.h"
#include "text_buffer.h"

namespace zmora {

// Words in text: what is left once spaces and punctuation are taken out. A script
// that puts no spaces between words counts its characters one by one.
size_t count_words(std::string_view text);
// Words in what the document shows: markers and link targets are not words.
size_t count_words(const Document& document);

struct SearchHit {
  TextPos begin;
  TextPos end;
};

struct SearchOptions {
  bool match_case = false;  // ASCII letters; other characters have to match as written
  bool whole_word = false;
};

// The first match at or after `from`, up to the end of the text. The query is matched
// within one line of the text at a time.
bool find_text(const TextBuffer& buffer, std::string_view query, const SearchOptions& options, TextPos from, SearchHit* hit);
// The last match that lies before `before`, down to the start of the text.
bool find_text_back(const TextBuffer& buffer, std::string_view query, const SearchOptions& options, TextPos before,
                    SearchHit* hit);
// Every match, the first `limit` of them.
std::vector<SearchHit> find_all(const TextBuffer& buffer, std::string_view query, const SearchOptions& options, size_t limit);

}  // namespace zmora
