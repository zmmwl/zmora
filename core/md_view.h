#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "md_ast.h"

namespace zmora {

// Kinds of text an editor draws differently. A run's flags are OR-ed.
enum ViewFlag : uint32_t {
  kViewItalic = 1,
  kViewBold = 2,
  kViewStrike = 4,
  kViewHighlight = 8,
  kViewCode = 16,
  kViewLink = 32,      // link text, autolink text
  kViewMath = 64,
  kViewImage = 128,
  kViewHtml = 256,
  kViewFootnote = 512,
  kViewLiteral = 1024,   // text that is shown as written and produces no output
  kViewRevealed = 2048,  // syntax markers of a construct the caret is in
};

// A stretch of shown text with one set of kinds.
struct ViewRun {
  uint32_t start = 0;  // byte range in the shown text
  uint32_t end = 0;
  uint32_t flags = 0;
  uint32_t node = kNone;  // innermost link or image node, for its target
};

// Syntax the view leaves out: a content range that is one marker of a construct.
struct Concealed {
  uint32_t start;
  uint32_t end;
  bool leading;  // the marker before the construct's text; else the one after it
};

// What a seamless live preview shows for one block: its text with the syntax of every
// inline construct that does not hold the caret left out.
struct BlockView {
  std::string text;
  // Content offset at every character boundary of `text`, in order; index into it is a
  // character position in `text`, which is what a text layout maps pixels to.
  std::vector<uint32_t> offsets;
  // Consecutive runs covering `text` completely.
  std::vector<ViewRun> runs;
  // The markers left out, in order. Their inner ends are where a caret entering the
  // construct from outside stops first.
  std::vector<Concealed> concealed;

  // Nearest shown boundary for a content offset: one that is not inside syntax that is
  // left out, and not inside a character.
  size_t to_display(uint32_t content_offset) const;
  uint32_t to_content(size_t display_offset) const;
};

// View of `text`[from, to), whose inline nodes lie in `inlines` starting at `first`.
// `focus` is the caret's content offset, or kNone when the block is not the one being
// edited: a construct whose range holds the caret strictly inside shows its syntax.
BlockView make_block_view(std::string_view text, const std::vector<InlineNode>& inlines, uint32_t first, uint32_t from,
                          uint32_t to, uint32_t focus);

}  // namespace zmora
