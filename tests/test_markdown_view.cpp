#include <string>

#include "markdown_doc.h"
#include "md_view.h"
#include "test_util.h"

using namespace zmora;

namespace {

struct Parsed {
  TextBuffer buffer;
  MarkdownDocument doc;
  explicit Parsed(std::string_view text) : doc(buffer) {
    buffer.load(text);
    doc.refresh();
  }
};

// "kind:number" for every row, e.g. "p", "h1", "empty*", "item", "code".
std::string rows_text(const MarkdownDocument& doc) {
  std::string out;
  for (const Row& row : doc.rows()) {
    if (!out.empty()) out += ' ';
    switch (row.kind) {
      case RowKind::Paragraph: out += 'p'; break;
      case RowKind::Heading: out += "h" + std::to_string(row.heading_level); break;
      case RowKind::Code: out += "code"; break;
      case RowKind::Math: out += "math"; break;
      case RowKind::FrontMatter: out += "front"; break;
      case RowKind::Html: out += "html"; break;
      case RowKind::Table: out += "table"; break;
      case RowKind::Toc: out += "toc"; break;
      case RowKind::Rule: out += "rule"; break;
      case RowKind::Empty: out += row.virtual_end ? "end" : "empty"; break;
      case RowKind::EmptyItem: out += "item"; break;
      case RowKind::EmptyQuote: out += "quote"; break;
    }
    if (row.item_start) out += "*" + std::to_string(row.number);
    if (row.quote_start) out += "q";
    out += "@" + std::to_string(row.line);
  }
  return out;
}

std::string shown(std::string_view markdown, uint32_t focus) {
  TextBuffer buffer;
  buffer.load(markdown);
  const Document doc = parse_markdown(buffer);
  const Block& paragraph = *doc.root->first_child;
  const std::string content = doc.content(paragraph);
  return make_block_view(content, paragraph.inlines, paragraph.inline_root, 0, static_cast<uint32_t>(content.size()),
                         focus)
      .text;
}

std::string flags_text(std::string_view markdown, uint32_t focus) {
  TextBuffer buffer;
  buffer.load(markdown);
  const Document doc = parse_markdown(buffer);
  const Block& paragraph = *doc.root->first_child;
  const std::string content = doc.content(paragraph);
  const BlockView view =
      make_block_view(content, paragraph.inlines, paragraph.inline_root, 0, static_cast<uint32_t>(content.size()), focus);
  std::string out;
  for (const ViewRun& run : view.runs) {
    if (!out.empty()) out += ' ';
    uint32_t flags = run.flags;
    std::string mark;
    if (flags & kViewBold) mark += 'B';
    if (flags & kViewItalic) mark += 'I';
    if (flags & kViewCode) mark += 'C';
    if (flags & kViewLink) mark += 'L';
    if (flags & kViewMath) mark += 'M';
    if (flags & kViewImage) mark += 'I';
    if (flags & kViewRevealed) mark += 'R';
    out += "[" + (mark.empty() ? std::string("-") : mark) + "]" + view.text.substr(run.start, run.end - run.start);
  }
  return out;
}

}  // namespace

TEST_CASE(view_hides_syntax_away_from_the_caret) {
  CHECK_EQ(shown("a **b** *c* ~~d~~ ==e== `f` [g](/u \"t\") ![i](/img) <https://x.y> $z$ kNone", kNone),
           "a b c d e f g ![i](/img) https://x.y $z$ kNone");
  // A bare address and an image have nothing to reveal.
  CHECK_EQ(shown("www.example.com a@b.co", 5), "www.example.com a@b.co");
}

TEST_CASE(view_reveals_only_what_holds_the_caret) {
  // Offsets: `a **b** ` ends at 8; the link spans [8, 19).
  CHECK_EQ(shown("a **b** [c](/u)", 3), "a **b** c");   // inside the emphasis
  CHECK_EQ(shown("a **b** [c](/u)", 9), "a b [c](/u)");  // inside the link text
  // At the very edge a construct stays rendered.
  CHECK_EQ(shown("a **b** [c](/u)", 2), "a b c");
  CHECK_EQ(shown("a **b** [c](/u)", 7), "a b c");
  // Code shows its backticks, an autolink its brackets.
  CHECK_EQ(shown("`code` <https://x.y>", 2), "`code` https://x.y");
  CHECK_EQ(shown("`code` <https://x.y>", 10), "code <https://x.y>");
}

TEST_CASE(view_reveals_what_encloses_the_caret) {
  // Caret in the emphasis inside the link: both show their syntax.
  CHECK_EQ(shown("[**x**](/u)", 3), "[**x**](/u)");
  CHECK_EQ(shown("[**x**](/u)", 1), "[x](/u)");
}

TEST_CASE(view_maps_offsets_both_ways) {
  TextBuffer buffer;
  buffer.load("ab **cd** ef\ngh [ij](/u)");
  const Document doc = parse_markdown(buffer);
  const Block& paragraph = *doc.root->first_child;
  const std::string content = doc.content(paragraph);
  CHECK_EQ(content, "ab **cd** ef\ngh [ij](/u)");
  const BlockView view = make_block_view(content, paragraph.inlines, paragraph.inline_root, 0,
                                         static_cast<uint32_t>(content.size()), kNone);
  CHECK_EQ(view.text, "ab cd ef\ngh ij");
  CHECK_EQ(view.offsets.size(), view.text.size() + 1);
  // Content: a0 b1 ' '2 '*'3 '*'4 c5 d6 '*'7 '*'8 ' '9 e10 f11 '\n'12 g13 h14 ' '15
  // '['16 i17 j18 ']'19 '('/20
  CHECK_EQ(view.to_content(3), 5u);
  CHECK_EQ(view.to_content(4), 6u);
  CHECK_EQ(view.to_content(8), 12u);  // the line break
  CHECK_EQ(view.to_content(12), 17u);
  CHECK_EQ(view.to_display(5), 3u);
  CHECK_EQ(view.to_display(7), 4u);  // inside the closing `**`: the nearer boundary
  CHECK_EQ(view.to_display(8), 5u);
  CHECK_EQ(view.to_display(6), 4u);
  // Inside the link's target: before or after it by distance.
  CHECK_EQ(view.to_display(17), 12u);
  CHECK_EQ(view.to_display(20), 13u);
  CHECK_EQ(view.to_display(22), 14u);
  CHECK_EQ(view.to_display(999), 14u);

  // Every character is one position in the shown text, whatever its byte length.
  Parsed wide("\xE4\xB8\xAD\xE6\x96\x87 **\xE7\xB2\x97** x");
  const Block& paragraph_wide = *wide.doc.parse().root->first_child;
  const std::string wide_content = wide.doc.parse().content(paragraph_wide);
  const BlockView wide_view = make_block_view(wide_content, paragraph_wide.inlines, paragraph_wide.inline_root, 0,
                                              static_cast<uint32_t>(wide_content.size()), kNone);
  CHECK_EQ(wide_view.text, "\xE4\xB8\xAD\xE6\x96\x87 \xE7\xB2\x97 x");
  CHECK_EQ(wide_view.offsets.size(), 7u);
  CHECK_EQ(wide_view.to_content(3), 9u);
  CHECK_EQ(wide_view.to_content(4), 14u);
  CHECK_EQ(wide_view.to_display(9), 3u);
  CHECK_EQ(wide_view.to_display(12), 4u);
}

TEST_CASE(view_runs_carry_styles) {
  CHECK_EQ(flags_text("a **b** *c*", kNone), "[-]a  [B]b [-]  [I]c");
  // Revealed syntax takes the styles of what it belongs to.
  CHECK_EQ(flags_text("[**x**](/u)", 3), "[R][ [LR]** [BL]x [LR]** [R]](/u)");
  CHECK_EQ(flags_text("`c` <https://x.y>", kNone), "[C]c [-]  [L]https://x.y");
  CHECK_EQ(flags_text("$m$ ![i](/img) k", kNone), "[M]$m$ [-]  [I]![i](/img) [-] k");
  // Bare address, emphasized link text.
  CHECK_EQ(flags_text("*a@b.co* www.x.y", kNone), "[IL]a@b.co [-]  [L]www.x.y");
}

TEST_CASE(view_range_of_a_table_cell) {
  TextBuffer buffer;
  buffer.load("| a **b** | c |\n| - | - |\n");
  const Document doc = parse_markdown(buffer);
  const Block& table = *doc.root->first_child;
  const TableCell& cell = table.rows[0].cells[0];
  const std::string_view line = doc.line(0);
  const BlockView view = make_block_view(line, table.inlines, cell.inline_root, cell.start, cell.end, kNone);
  CHECK_EQ(std::string(line.substr(cell.start, cell.end - cell.start)), "a **b**");
  CHECK_EQ(view.text, "a b");
  CHECK_EQ(view.to_content(2), 6u);
}

TEST_CASE(doc_rows_follow_the_block_structure) {
  // A document ends with a paragraph to type in, whether or not the text ends with a
  // line break.
  CHECK_EQ(rows_text(Parsed("abc").doc), "p@0 end@0");
  CHECK_EQ(rows_text(Parsed("abc\n").doc), "p@0 end@1");
  // Of the blank lines after a block all but the first are empty paragraphs, and the
  // last line of the text counts as a blank one.
  CHECK_EQ(rows_text(Parsed("abc\n\n").doc), "p@0 empty@2");
  CHECK_EQ(rows_text(Parsed("abc\n\n\n").doc), "p@0 empty@2 empty@3");
  CHECK_EQ(rows_text(Parsed("").doc), "empty@0");
  CHECK_EQ(rows_text(Parsed("\n\n\n").doc), "empty@1 empty@2 empty@3");
  // Inside a quote, a blank line is a line of markers; two in a row end with a paragraph.
  CHECK_EQ(rows_text(Parsed("> a\n>\n> b\n").doc), "pq@0 p@2 end@3");
  CHECK_EQ(rows_text(Parsed("> a\n>\n> \n> b\n").doc), "pq@0 empty@2 p@3 end@4");
  Parsed markers("> a\n>\n> \n> b\n");
  // It is the line's end; after a bare ">" a space has to be put down first.
  Parsed spaced("> a\n>\n> \n> b\n");
  CHECK(spaced.doc.rows()[1].quote_line && !spaced.doc.rows()[1].pad);
  CHECK_EQ(spaced.doc.start_of(spaced.doc.rows()[1]), TextPos(2, 2));
  Parsed bare("> a\n>\n>\n> b\n");
  CHECK(bare.doc.rows()[1].quote_line && bare.doc.rows()[1].pad);
  CHECK_EQ(bare.doc.start_of(bare.doc.rows()[1]), TextPos(2, 1));
  CHECK_EQ(bare.doc.separator_before(bare.doc.rows()[1]), " ");

  CHECK_EQ(rows_text(Parsed("# H\n\n> q1\n> q2\n\n- a\n- b\n  - c\n\n1. x\n2. y\n").doc),
           "h1@0 pq@2 p*1@5 p*2@6 p*1@7 p*1@9 p*2@10 end@11");
  // Each item is numbered from its own list; a nested list starts again.
  CHECK_EQ(rows_text(Parsed("- \n> \n").doc), "item*1@0 quoteq@1 end@2");
  CHECK_EQ(rows_text(Parsed("> - \n").doc), "item*1q@0 end@1");
  CHECK_EQ(rows_text(Parsed("```js\ncode\n```\n$$\nm\n$$\n---\n[TOC]\n").doc),
           "code@0 math@3 rule@6 toc@7 end@8");
  Parsed mixed("- a\n\n  second paragraph\n\n  > quoted\n\n- b\n");
  const std::vector<Row>& rows = mixed.doc.rows();
  CHECK_EQ(rows.size(), 5u);
  if (rows.size() == 5) {
    CHECK(rows[0].item_start && !rows[1].item_start && !rows[1].quote_start);
    CHECK(!rows[2].item_start && rows[2].quote_start && rows[2].item == rows[0].item);
    CHECK(rows[3].item_start && rows[3].number == 2);
    CHECK_EQ(rows[1].indent, 1u);
    CHECK_EQ(rows[2].indent, 2u);
  }
}

TEST_CASE(doc_rows_for_footnotes_and_tables) {
  Parsed parsed("Ref[^a]\n\n| h |\n| - |\n| c |\n\n[^a]: note\n\n    more\n");
  CHECK_EQ(rows_text(parsed.doc), "p@0 table@2 p@6 p@8 end@9");
  const std::vector<Row>& rows = parsed.doc.rows();
  CHECK(rows[2].footnote != nullptr);
  CHECK(rows[3].footnote == nullptr);
  CHECK_EQ(rows[2].indent, 1u);
}

TEST_CASE(doc_row_of_line_and_start) {
  Parsed parsed("# H\n\nabc\n\n- item\n- \n> \n");
  const MarkdownDocument& doc = parsed.doc;
  CHECK_EQ(doc.row_at_line(0), 0u);
  // A blank line between blocks belongs to the row that follows it.
  CHECK_EQ(doc.row_at_line(1), 1u);
  CHECK_EQ(doc.row_at_line(2), 1u);
  CHECK_EQ(doc.row_at_line(4), 2u);
  CHECK_EQ(doc.row_at_line(5), 3u);
  CHECK_EQ(doc.row_at_line(6), 4u);
  CHECK_EQ(doc.row_at_line(99), doc.rows().size() - 1);
  CHECK_EQ(doc.start_of(doc.rows()[0]), TextPos(0, 2));
  CHECK_EQ(doc.start_of(doc.rows()[1]), TextPos(2, 0));
  CHECK_EQ(doc.start_of(doc.rows()[3]), TextPos(5, 2));  // end of "- "
  CHECK_EQ(doc.start_of(doc.rows()[4]), TextPos(6, 2));  // end of "> "
}

TEST_CASE(doc_separator_before_the_last_paragraph) {
  CHECK_EQ(Parsed("").doc.separator_before(Parsed("").doc.rows()[0]), "");
  CHECK_EQ(Parsed("abc").doc.separator_before(Parsed("abc").doc.rows()[1]), "\n\n");
  CHECK_EQ(Parsed("abc\n").doc.separator_before(Parsed("abc").doc.rows()[1]), "\n");
  // A fence that is never closed is closed by it.
  CHECK_EQ(Parsed("```\ncode\n").doc.separator_before(Parsed("```\ncode\n").doc.rows()[1]), "```\n");
  CHECK_EQ(Parsed("~~~\ncode").doc.separator_before(Parsed("~~~\ncode").doc.rows()[1]), "~~~\n\n");
  CHECK_EQ(Parsed("$$\ncode").doc.separator_before(Parsed("$$\ncode").doc.rows()[1]), "$$\n\n");
  // An empty paragraph of its own needs nothing.
  Parsed three("abc\n\n\n");
  CHECK_EQ(three.doc.separator_before(three.doc.rows().back()), "");
}
