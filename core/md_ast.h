#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "line_source.h"
#include "text_buffer.h"

namespace zmora {

constexpr uint32_t kNone = 0xFFFFFFFFu;

enum class BlockType : uint8_t {
  Document,
  Paragraph,
  Heading,
  ThematicBreak,
  CodeBlock,
  Blockquote,
  List,
  ListItem,
  HtmlBlock,
  Table,
  MathBlock,
  FrontMatter,
  FootnoteDef,
  Toc,
};

enum class ListKind : uint8_t { Bullet, Ordered };
enum class CheckboxState : uint8_t { None, Unchecked, Checked };
enum class AlertKind : uint8_t { None, Note, Tip, Important, Warning, Caution };

// 0 = none, otherwise left / center / right.
enum class Align : uint8_t { None = 0, Left = 1, Center = 2, Right = 3 };

struct InlineNode;

struct TableCell {
  uint32_t start = 0;  // trimmed byte range within the row's source line
  uint32_t end = 0;
  Align alignment = Align::None;
  uint32_t inline_root = kNone;  // first inline node of the cell, in the table's arena
};

struct TableRow {
  uint32_t start = 0;  // trimmed byte range of the row within its source line
  uint32_t end = 0;
  bool delimiter = false;
  std::vector<TableCell> cells;
};

enum class InlineType : uint8_t {
  Text,
  Code,
  Softbreak,
  Hardbreak,
  Emphasis,
  Strong,
  Strikethrough,
  Highlight,
  Link,
  Image,
  Math,
  FootnoteRef,
  RawHtml,
  // Source the editor shows as written but that produces no output (link reference
  // definitions).
  Literal,
  Autolink,
};

// A node of the inline tree of one block. Offsets are in that block's content text
// (its content lines joined with '\n'); for table cells they are offsets in the
// source line of the cell's row.
struct InlineNode {
  InlineType type = InlineType::Text;
  // Link/Image: the label is a reference-link label; the target comes from a definition.
  bool by_reference = false;
  uint32_t parent = kNone;
  uint32_t first_child = kNone;
  uint32_t last_child = kNone;
  uint32_t prev = kNone;
  uint32_t next = kNone;

  uint32_t start = 0;  // whole node, markers included
  uint32_t end = 0;
  uint32_t content_start = 0;  // text between the markers
  uint32_t content_end = 0;

  // Emphasis-like nodes: source ranges of the opening and closing delimiter runs.
  uint32_t open_start = kNone;
  uint32_t open_end = kNone;
  uint32_t close_start = kNone;
  uint32_t close_end = kNone;

  // Link / Image: destination and title inside the inline parentheses.
  uint32_t dest_start = kNone;
  uint32_t dest_end = kNone;
  uint32_t title_start = kNone;
  uint32_t title_end = kNone;
  // Reference links: the label as written (falls back to content_start..content_end).
  uint32_t label_start = kNone;
  uint32_t label_end = kNone;
  // Math: delimiter length. Code: backtick run length. FootnoteRef: label range.
  uint32_t delimiter_length = 0;
};

// Extensions beyond CommonMark that the parser honors.
struct ParseOptions {
  bool gfm = true;            // tables, strikethrough, task lists, autolinks
  bool front_matter = true;   // YAML front matter between --- fences
  bool math = true;           // $...$ and $$...$$
  bool footnotes = true;      // [^label]: definition and [^label] reference
  bool toc = true;            // [TOC]
  bool github_alerts = true;  // [!NOTE] and friends at the start of a block quote
  bool highlight = true;      // ==text==
};

// A resolved link reference definition.
struct LinkDef {
  std::string destination;
  std::string title;
};

struct Block {
  BlockType type = BlockType::Document;
  Block* parent = nullptr;
  Block* first_child = nullptr;
  Block* last_child = nullptr;
  Block* prev = nullptr;
  Block* next = nullptr;

  // Source lines owned by the block, marker lines included: [line_start, line_end).
  size_t line_start = 0;
  size_t line_end = 0;

  // Content lines. Line (content_line_start + i) contributes content_leading_spaces(i)
  // spaces followed by its text from column content_prefix(i) to its end (minus trim_end
  // on the last one). The columns are byte offsets into the raw source line; the spaces
  // come from a tab that a code block boundary cut through.
  size_t content_line_start = 0;
  uint32_t content_line_count = 0;
  uint32_t prefix = 0;             // used when there is a single content line
  std::vector<uint32_t> prefixes;  // used when there are several
  uint32_t trim_end = 0;
  size_t content_length = 0;  // length of the content lines joined with '\n'

  // Paragraph
  uint32_t defs_end = 0;  // content offset where leading link reference definitions end
  bool defs_only = false;
  bool defs_checked = false;  // leading definitions have already been extracted

  // Heading
  uint8_t heading_level = 0;
  bool setext = false;
  uint32_t marker_start = 0;  // ATX: the '#' run. ListItem / FootnoteDef: the marker.
  uint32_t marker_end = 0;

  // Code block
  bool fenced = false;
  bool closed = false;  // fenced code, math block and front matter: saw the closer
  char fence_char = 0;
  uint8_t fence_length = 0;
  uint32_t fence_indent = 0;
  uint32_t info_start = 0;  // info string within the opening fence line
  uint32_t info_end = 0;

  // HTML block
  uint8_t html_type = 0;

  // List
  ListKind list_kind = ListKind::Bullet;
  char list_marker = 0;  // '-', '+', '*', '.' or ')'
  uint32_t start_number = 1;
  bool tight = true;

  // List item
  uint32_t content_column = 0;  // column where the item's content begins
  CheckboxState checkbox = CheckboxState::None;
  uint32_t checkbox_start = 0;
  uint32_t checkbox_end = 0;

  // Blockquote
  AlertKind alert = AlertKind::None;
  uint32_t alert_start = 0;
  uint32_t alert_end = 0;
  size_t alert_line = 0;

  // Table: rows[r] is source line line_start + r.
  std::vector<TableRow> rows;
  uint32_t columns = 0;

  // Footnote definition
  uint32_t label_start = 0;
  uint32_t label_end = 0;

  // Inline tree
  std::vector<InlineNode> inlines;
  uint32_t inline_root = kNone;

  // Last line inside this block was blank; drives the tight / loose list decision.
  bool last_line_blank = false;

  // Footnote definitions hold the note's blocks the way a list item holds its own.
  bool is_container() const {
    return type == BlockType::Document || type == BlockType::Blockquote || type == BlockType::List ||
           type == BlockType::ListItem || type == BlockType::FootnoteDef;
  }

  // A content column packs the byte offset (low 28 bits) and up to 15 leading spaces.
  static constexpr uint32_t kColumnOffsetMask = 0x0FFFFFFFu;

  uint32_t content_prefix(size_t index) const {
    return (prefixes.empty() ? prefix : prefixes[index]) & kColumnOffsetMask;
  }

  // Spaces that belong to the content of line `index` although not present in the
  // source: the remainder of a tab that a code block's indentation ended inside.
  uint32_t content_leading_spaces(size_t index) const {
    return (prefixes.empty() ? prefix : prefixes[index]) >> 28;
  }

  static uint32_t pack_column(uint32_t offset, uint32_t leading_spaces) {
    return (std::min<uint32_t>(leading_spaces, 15u) << 28) | (offset & kColumnOffsetMask);
  }
};

// The parsed document. Blocks are owned by the document; links between them are raw
// pointers. `source` must outlive the document.
struct Document {
  const LineSource* source = nullptr;
  ParseOptions options;
  std::vector<std::unique_ptr<Block>> arena;
  Block* root = nullptr;
  std::unordered_map<std::string, LinkDef> link_defs;
  std::vector<Block*> footnotes;  // definitions in document order
  std::vector<Block*> headings;   // headings in document order

  std::string_view line(size_t index) const { return source->line(index); }

  // Link reference definition for an already normalized label, or null.
  const LinkDef* find_link(std::string_view label) const {
    const auto it = link_defs.find(std::string(label));
    return it == link_defs.end() ? nullptr : &it->second;
  }

  Block* create_block(BlockType type, Block* parent);

  // Content lines of `block` joined with '\n'.
  void append_content(const Block& block, std::string& out) const;
  std::string content(const Block& block) const;

  // Source position of content offset `offset` of `block`. The result is clamped.
  TextPos content_pos(const Block& block, size_t offset) const;
  // Content offset of a position on a content line of `block`.
  size_t content_offset(const Block& block, TextPos pos) const;

  // First word of a fenced code block's info string, entity- and backslash-decoded.
  std::string code_language(const Block& block) const;

  // Footnote definition whose label is exactly `label`, or null.
  const Block* find_footnote(std::string_view label) const;
};

}  // namespace zmora
