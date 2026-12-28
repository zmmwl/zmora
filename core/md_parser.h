#pragma once

#include <string>

#include "md_ast.h"

namespace zmora {

// Parses the whole document. `source` must outlive the returned document.
Document parse_markdown(const LineSource& source, const ParseOptions& options = {});

// HTML for the whole document. Extensions that CommonMark has no HTML for (math,
// footnotes, [TOC], front matter, alerts) are rendered as zmora-specific markup.
std::string render_html(const Document& doc);

// One line per block, indented by depth: a compact view used by tests and debugging.
std::string block_outline(const Document& doc);

}  // namespace zmora
