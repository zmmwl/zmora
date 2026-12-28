#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "md_ast.h"
#include "md_parser.h"

// Functions shared between the block parser, the inline parser and the HTML renderer.
// Not part of the public core API.
namespace zmora::md {

// Fills a fresh document with its block structure. Inlines are not parsed yet.
void parse_blocks(Document& doc, const ParseOptions& options);

// Parses `block`'s content into block.inlines. Table blocks parse each cell instead,
// into the same arena.
void parse_inlines(Document& doc, Block& block);

// Tries to read a link reference definition in `text` starting at `pos` (the start of
// one of its lines). Returns the offset just past the definition, or npos. The
// definition's destination and title come back decoded; the label comes back normalized.
size_t parse_link_definition(std::string_view text, size_t pos, std::string& label, LinkDef& def);

// Case-folds and collapses whitespace, the way link labels are compared. Backslash
// escapes are not resolved, on either side of a reference.
std::string normalize_label(std::string_view label);

// Backslash escapes, then entity references, as for link destinations and info strings.
std::string decode_plain(std::string_view text);
std::string unescape_backslashes(std::string_view text);

// Resolves `&name;`, `&#123;` and `&#x1F;` (with or without the semicolon where HTML
// allows) at the start of `text`. Returns the consumed length, or 0.
size_t decode_entity(std::string_view text, std::string& out);

// HTML block start condition (1-7) matched by `line` from `pos`, or 0.
// Type 7 cannot interrupt a paragraph, so it needs `allow_type7`.
int html_block_start_type(std::string_view line, size_t pos, bool allow_type7);
bool html_block_ends(int type, std::string_view line);

// End of a complete open or closing HTML tag starting at `pos` ('<'), or npos. When
// given, `reached` is raised to the farthest position the scan looked at.
size_t scan_html_tag(std::string_view text, size_t pos, size_t* reached = nullptr);

// End of any raw inline HTML starting at `pos` ('<'): tag, comment, processing
// instruction, declaration or CDATA section. npos when it is none of these. `reached` is
// raised only for the tag.
size_t scan_html_raw(std::string_view text, size_t pos, size_t* reached = nullptr);

// End of an autolink in angle brackets starting at `pos` ('<'); sets `email` for
// `<user@host>`. npos when the text is not an autolink. `reached` as for scan_html_tag.
size_t scan_autolink(std::string_view text, size_t pos, bool& email, size_t* reached = nullptr);

// InlineNode::delimiter_length of an Autolink node.
constexpr uint32_t kAutolinkUri = 0;        // <scheme:rest>
constexpr uint32_t kAutolinkEmail = 1;      // <user@host>
constexpr uint32_t kAutolinkBare = 2;       // www.…, http://…, mailto:…
constexpr uint32_t kAutolinkBareEmail = 3;  // user@host without the brackets

bool is_unicode_punctuation(uint32_t cp);
bool is_unicode_whitespace(uint32_t cp);
bool is_ascii_punctuation(char c);

// Length of the backtick run starting at `pos`.
size_t backtick_run(std::string_view text, size_t pos);

// For a backtick run at `pos`: the matching closer's position, or npos. On success
// `content_start` / `content_end` bound the text between the two runs.
size_t find_code_span(std::string_view text, size_t pos, size_t& content_start, size_t& content_end);

}  // namespace zmora::md
