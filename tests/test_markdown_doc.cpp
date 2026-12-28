#include <chrono>
#include <cstdio>
#include <string>

#include "md_parser.h"
#include "test_util.h"

using namespace zmora;

namespace {

std::string html(std::string_view markdown, ParseOptions options = ParseOptions()) {
  StringLineSource source(markdown);
  return render_html(parse_markdown(source, options));
}

std::string outline(std::string_view markdown) {
  StringLineSource source(markdown);
  return block_outline(parse_markdown(source));
}

std::string repeat(size_t count, std::string_view unit) {
  std::string out;
  for (size_t i = 0; i < count; ++i) out.append(unit);
  return out;
}

// Child number `index` of `parent`.
const Block* child(const Block* parent, size_t index) {
  const Block* block = parent ? parent->first_child : nullptr;
  while (index-- > 0 && block) block = block->next;
  return block;
}

// Whether [start, end) of every node is a valid range and children lie inside their
// parent, in order, linked both ways.
void check_inline_ranges(const Block& block, size_t text_length) {
  for (size_t index = 0; index < block.inlines.size(); ++index) {
    const InlineNode& node = block.inlines[index];
    CHECK_LT(node.start, node.end + 1);
    CHECK_LT(node.end, text_length + 1);
    uint32_t previous = kNone;
    for (uint32_t i = node.first_child; i != kNone; i = block.inlines[i].next) {
      CHECK_LT(i, block.inlines.size());
      const InlineNode& inner = block.inlines[i];
      CHECK_EQ(inner.parent, index);
      CHECK_EQ(inner.prev, previous);
      CHECK_GE(inner.start, node.start);
      CHECK_LE(inner.end, node.end);
      if (previous != kNone) CHECK_GE(inner.start, block.inlines[previous].end);
      previous = i;
    }
    CHECK_EQ(node.last_child, previous);
  }
}

}  // namespace

TEST_CASE(doc_empty_and_blank_input) {
  CHECK_EQ(html(""), "");
  CHECK_EQ(html("\n\n\n"), "");
  CHECK_EQ(html("   \n\t\n"), "");
  CHECK_EQ(outline(""), "");
}

TEST_CASE(doc_line_endings) {
  CHECK_EQ(html("# T\r\n\r\na\r\nb\r\n"), "<h1>T</h1>\n<p>a\nb</p>\n");
  CHECK_EQ(html("- x\r\n  y\r\n"), "<ul>\n<li>x\ny</li>\n</ul>\n");
  CHECK_EQ(html("a\r"), "<p>a</p>\n");
  CHECK_EQ(html("a\n"), "<p>a</p>\n");
}

TEST_CASE(doc_block_line_ranges) {
  // [line_start, line_end) covers every line a block owns; blank separators stay out.
  CHECK_EQ(outline("# H\n\npara\nline\n\n> quote\n\n- a\n  b\n\n```js\ncode\n```\n\n| h |\n| - |\n| c |\n\n---\n"),
           "heading 1 0-1\nparagraph 2-4\nblockquote 5-6\n  paragraph 5-6\nlist bullet '-' start=1 tight 7-9\n"
           "  item 7-9\n    paragraph 7-9\ncode fenced '`' x3 lang=\"js\" 10-13\ntable columns=1 rows=3 14-17\n"
           "thematic_break 18-19\n");
}

TEST_CASE(doc_block_content) {
  const std::string text = "``` c++ title=\"x\"\ncode\n```\n";
  StringLineSource source(text);
  const Document doc = parse_markdown(source);
  const Block* code = child(doc.root, 0);
  CHECK(code->type == BlockType::CodeBlock);
  CHECK_EQ(doc.code_language(*code), "c++");
  CHECK_EQ(doc.content(*code), "code");
}

TEST_CASE(doc_content_positions) {
  const std::string text =
      "1. First paragraph\n   second line\n\n   > quote line\n   > quote *line* two\n\n   ```\n   indented code\n   ```\n";
  StringLineSource source(text);
  const Document doc = parse_markdown(source);
  const Block* item = child(child(doc.root, 0), 0);
  const Block* paragraph = child(item, 0);
  const Block* quote = child(item, 1);
  const Block* quoted = child(quote, 0);
  const Block* code = child(item, 2);
  CHECK(paragraph->type == BlockType::Paragraph);
  CHECK(quoted->type == BlockType::Paragraph);
  CHECK(code->type == BlockType::CodeBlock);
  CHECK_EQ(doc.content(*paragraph), "First paragraph\nsecond line");
  CHECK_EQ(doc.content(*quoted), "quote line\nquote *line* two");
  CHECK_EQ(doc.content(*code), "indented code");

  // Offsets in the content map back to where the text stands in the source.
  CHECK_EQ(doc.content_pos(*paragraph, 0), TextPos(0, 3));
  CHECK_EQ(doc.content_pos(*paragraph, 16), TextPos(1, 3));
  CHECK_EQ(doc.content_pos(*quoted, 11), TextPos(4, 5));
  CHECK_EQ(doc.content_pos(*quoted, 17), TextPos(4, 11));
  CHECK_EQ(doc.content_pos(*code, 0), TextPos(7, 3));
  CHECK_EQ(doc.content_pos(*code, 8), TextPos(7, 11));
  for (const Block* block : {paragraph, quoted}) {
    const size_t length = doc.content(*block).size();
    for (size_t offset = 0; offset <= length; ++offset) {
      CHECK_EQ(doc.content_offset(*block, doc.content_pos(*block, offset)), offset);
    }
  }
}

TEST_CASE(doc_tab_cut_by_code_indentation) {
  const std::string text = "- x\n\n\t\tcode\n";
  StringLineSource source(text);
  const Document doc = parse_markdown(source);
  const Block* item = child(child(doc.root, 0), 0);
  const Block* code = item->last_child;
  CHECK(code->type == BlockType::CodeBlock);
  // The item's content column is 2; the second tab reaches column 8, so 2 columns of it
  // are content.
  CHECK_EQ(doc.content(*code), "  code");
  CHECK_EQ(code->content_leading_spaces(0), 2u);
  CHECK_EQ(doc.content_pos(*code, 0), TextPos(2, 2));
  CHECK_EQ(doc.content_pos(*code, 2), TextPos(2, 2));
  CHECK_EQ(doc.content_offset(*code, TextPos(2, 2)), 2u);
  CHECK_EQ(doc.content_offset(*code, TextPos(2, 0)), 0u);
}

TEST_CASE(doc_tab_after_list_marker) {
  const std::string text = "*\ta\n*\tb\n\tcontinued\n";
  StringLineSource source(text);
  const Document doc = parse_markdown(source);
  const Block* second = child(child(doc.root, 0), 1);
  const Block* paragraph = child(second, 0);
  CHECK_EQ(doc.content(*paragraph), "b\ncontinued");
  CHECK_EQ(doc.content_pos(*paragraph, 0), TextPos(1, 2));
  CHECK_EQ(doc.content_pos(*paragraph, 2), TextPos(2, 1));
}

TEST_CASE(doc_inline_ranges_are_ordered) {
  const std::string text =
      "Text with *emphasis*, **strong**, `code`, [link](/url \"t\"), ![img](/i), <https://x.y>, &amp;, www.example.com,\n"
      "==hi==, ~~gone~~, $x+y$, [^n], [ref][], and a stray * and ` tick.\n\n"
      "| h *e* | `c\\|d` | k |\n| :- | :-: | -: |\n| a | b |\n\n"
      "# [ref]: /r\n\n[^n]: note *here*\n";
  StringLineSource source(text);
  const Document doc = parse_markdown(source);
  size_t checked = 0;
  for (const auto& owned : doc.arena) {
    const Block& block = *owned;
    if (block.inlines.empty()) continue;
    checked += block.inlines.size();
    if (block.type == BlockType::Table) {
      for (const TableRow& row : block.rows) {
        for (const TableCell& cell : row.cells) {
          // A cell's nodes lie inside the cell's own slice of the row line.
          for (uint32_t i = cell.inline_root; i != kNone; i = block.inlines[i].next) {
            CHECK_GE(block.inlines[i].start, cell.start);
            CHECK_LE(block.inlines[i].end, cell.end);
          }
        }
      }
      continue;
    }
    check_inline_ranges(block, doc.content(block).size());
  }
  CHECK(checked > 20);
  // A link's children cover exactly its text between the brackets.
  const Block* paragraph = child(doc.root, 0);
  const InlineNode* link = nullptr;
  const InlineNode* image = nullptr;
  const InlineNode* emphasis = nullptr;
  for (const InlineNode& node : paragraph->inlines) {
    if (node.type == InlineType::Link) link = &node;
    if (node.type == InlineType::Image) image = &node;
    if (node.type == InlineType::Emphasis && !emphasis) emphasis = &node;
  }
  CHECK(link && image && emphasis);
  if (!link || !image || !emphasis) return;
  const std::string content = doc.content(*paragraph);
  const auto slice = [&](const InlineNode& node) { return content.substr(node.start, node.end - node.start); };
  CHECK_EQ(slice(*link), "[link](/url \"t\")");
  CHECK_EQ(content.substr(link->dest_start, link->dest_end - link->dest_start), "/url");
  CHECK_EQ(content.substr(link->title_start, link->title_end - link->title_start), "t");
  CHECK_EQ(slice(*image), "![img](/i)");
  CHECK_EQ(content.substr(image->content_start, image->content_end - image->content_start), "img");
  CHECK_EQ(slice(*emphasis), "*emphasis*");
  CHECK_EQ(content.substr(emphasis->content_start, emphasis->content_end - emphasis->content_start), "emphasis");
}

TEST_CASE(doc_link_definitions) {
  // The first definition of a label wins, and definitions count wherever they stand.
  // A container left without visible text still renders, as in the reference parser.
  CHECK_EQ(html("[a]: /first\n[a]: /second\n\n> [b]: /in-quote\n\n- [c]: /in-list\n\n[a] [b] [c] [missing]\n"),
           "<blockquote>\n</blockquote>\n<ul>\n<li></li>\n</ul>\n"
           "<p><a href=\"/first\">a</a> <a href=\"/in-quote\">b</a> <a href=\"/in-list\">c</a> [missing]</p>\n");
}

TEST_CASE(doc_headings_in_order) {
  const std::string text = "# One\n\n> ## Two\n\n1. ### Three\n\nSetext\n======\n\nText\n";
  StringLineSource source(text);
  const Document doc = parse_markdown(source);
  CHECK_EQ(doc.headings.size(), 4u);
  if (doc.headings.size() != 4) return;
  CHECK_EQ(doc.headings[0]->heading_level, 1);
  CHECK_EQ(doc.headings[1]->heading_level, 2);
  CHECK_EQ(doc.headings[2]->heading_level, 3);
  CHECK_EQ(doc.headings[3]->heading_level, 1);
  CHECK(doc.headings[3]->setext);
  CHECK_EQ(doc.content(*doc.headings[2]), "Three");
  CHECK_EQ(doc.content(*doc.headings[3]), "Setext");
}

TEST_CASE(doc_hostile_input) {
  // Every input must come back as text, quickly, however it abuses the syntax.
  const auto run = [&](std::string text, const char* label) {
    const auto start = std::chrono::steady_clock::now();
    const std::string out = html(text);
    const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    // Slow cases are listed, so that a regression can be told apart at a glance.
    if (spent.count() >= 100) std::printf("  slow: %s, %lld ms\n", label, static_cast<long long>(spent.count()));
    CHECK_LT(spent.count(), 3000LL);
    return out;
  };
  const std::string asterisks(200000, '*');
  run(asterisks, "unbalanced emphasis");
  run(std::string(100000, '*') + "a" + std::string(100000, '*'), "long emphasis run");
  run(std::string(5000, '[') + "x" + std::string(5000, ']'), "nested brackets");
  run(std::string(20000, '('), "unbalanced parentheses");
  run(std::string(3000, '>') + " deep", "deep quotes");
  run(std::string(20000, '[') + 'a' + std::string(20000, ']'), "long label");
  run(std::string(100000, '`') + "a", "long backtick run");
  std::string mixed_backticks;
  for (size_t length = 1; length <= 600; ++length) mixed_backticks.append(length, '`');
  run(mixed_backticks + " `code` after", "backtick runs of every length");
  run(std::string(200000, '<'), "angle brackets");
  run(repeat(100000, "<!--"), "unclosed comments");
  run(repeat(100000, "<?"), "unclosed instructions");
  run(repeat(50000, "<![CDATA["), "unclosed CDATA");
  run(repeat(100000, "<!a"), "unclosed declarations");
  run(repeat(100000, "<a b=\""), "unclosed attribute values");
  run(repeat(100000, "<a"), "bare tags");
  run(repeat(50000, "[a](b("), "links with unbalanced parentheses");
  run(repeat(100000, "[a]("), "links without a destination");
  run(repeat(50000, "$a "), "dollar signs");
  run(std::string(200000, '&'), "entity references");
  run(std::string(200000, '\\'), "backslashes");
  run(std::string(200000, ' ') + "x", "a very long line of spaces");
  std::string invalid("a\0b\n\0\n", 6);
  invalid += "\xFF\xFE>\x80\xC3(*em* ";
  invalid.append(10, '\0');
  invalid += "\n\xE4\xB8\xAD\x80\n";
  run(invalid, "invalid bytes");
  run(repeat(100000, "www."), "addresses without a domain");
  run(repeat(100000, "a@b.c "), "bare email addresses");
  run(repeat(100000, "x_ "), "underscores");
  run(repeat(100000, "~~"), "tildes");
  std::string blockquotes;
  for (size_t depth = 0; depth < 3000; ++depth) blockquotes.append(depth, '>').append(" x\n");
  run(blockquotes, "deeply nested quotes line by line");
  std::string list;
  for (size_t depth = 0; depth < 300; ++depth) list.append(depth * 2, ' ').append("- x\n");
  run(list, "deeply nested list");
  std::string table_rows = "| a | b |\n| - | - |\n";
  for (size_t row = 0; row < 20000; ++row) table_rows += "| 1 | 2 |\n";
  run(table_rows, "long table");
  // The guards must not show in ordinary output, however much of it there is.
  CHECK_EQ(html(std::string(999, '<') + "x <b>bold</b> `code` [l](/u)"),
           "<p>" + repeat(999, "&lt;") + "x <b>bold</b> <code>code</code> <a href=\"/u\">l</a></p>\n");
  const auto count = [](std::string_view text, std::string_view part) {
    size_t total = 0;
    for (size_t at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size())) ++total;
    return total;
  };
  CHECK_EQ(count(html(repeat(20000, "a `c` ")), "<code>c</code>"), 20000u);
  CHECK_EQ(count(html(repeat(20000, "<b>x</b> ")), "<b>x</b>"), 20000u);
  CHECK_EQ(count(html(repeat(20000, "[x](/u) ")), "<a href=\"/u\">x</a>"), 20000u);
  CHECK_EQ(count(html(repeat(20000, "$x$ ")), "zmora-math"), 20000u);
  CHECK_EQ(count(html(repeat(20000, "<!-- c --> ")), "<!-- c -->"), 20000u);
  CHECK_EQ(count(html(repeat(2000, "[a](b(c)) ")), "<a href=\"b(c)\">a</a>"), 2000u);
  // What made a block give up searching still comes back as the text it is.
  CHECK_EQ(html(repeat(100000, "[a](b(")), "<p>" + repeat(100000, "[a](b(") + "</p>\n");
  // (A line that begins with `<!--` would open an HTML block instead.)
  CHECK_EQ(html("x " + repeat(100000, "<!--")), "<p>x " + repeat(100000, "&lt;!--") + "</p>\n");
  CHECK_EQ(html(repeat(50000, "$a ")), "<p>" + repeat(49999, "$a ") + "$a</p>\n");
}

TEST_CASE(doc_large_document_performance) {
  // A document of the size nobody writes by hand, parsed and rendered in one go.
  std::string text;
  for (size_t section = 0; section < 400; ++section) {
    text += "## Section " + std::to_string(section) + "\n\n";
    for (size_t i = 0; i < 6; ++i) {
      text += "Lorem ipsum dolor sit amet, *consectetur* adipiscing elit, sed do eiusmod tempor "
              "incididunt ut labore et dolore magna aliqua. [Link](/path/to/resource) and `code` "
              "and **strong** text, with A quick brown fox jumps over the lazy dog repeatedly. "
              "Ut enim ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip.\n\n";
    }
    text += "- first item\n- second item with [a link](/x)\n  - nested item\n- third item\n\n";
    text += "| name | value | note |\n| --- | ---: | :- |\n| a | 1 | x |\n| b | 2 | y |\n\n";
    text += "```cpp\nint main() {\n  return 0;\n}\n```\n\n> A quote with *emphasis* and more text to make it long enough.\n\n";
  }
  StringLineSource source(text);
  const auto start = std::chrono::steady_clock::now();
  const Document doc = parse_markdown(source);
  const auto parsed = std::chrono::steady_clock::now();
  const std::string out = render_html(doc);
  const auto rendered = std::chrono::steady_clock::now();
  const auto ms = [](auto a, auto b) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
  };
  std::printf("  large document: %zu bytes in %lld ms, %zu blocks, html %lld ms\n", text.size(),
              static_cast<long long>(ms(start, parsed)), doc.arena.size(), static_cast<long long>(ms(parsed, rendered)));
  // Generous even for a debug build; a linear parser is far below it.
  CHECK_LT(ms(start, rendered), 5000LL);
  CHECK_EQ(doc.headings.size(), 400u);
  CHECK_EQ(doc.arena.size() > 5000u, true);
  CHECK_EQ(out.size() > text.size(), true);
}
