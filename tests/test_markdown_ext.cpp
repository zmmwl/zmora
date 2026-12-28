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

std::string outline(std::string_view markdown, ParseOptions options = ParseOptions()) {
  StringLineSource source(markdown);
  return block_outline(parse_markdown(source, options));
}

ParseOptions without(bool ParseOptions::*extension) {
  ParseOptions options;
  options.*extension = false;
  return options;
}

const char* kCheckbox = "<input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled=\"\"";

}  // namespace

TEST_CASE(ext_strikethrough) {
  CHECK_EQ(html("~foo~ and ~~bar~~"), "<p><del>foo</del> and <del>bar</del></p>\n");
  // Only runs of the same length pair up.
  CHECK_EQ(html("~foo~~bar~~"), "<p>~foo<del>bar</del></p>\n");
  CHECK_EQ(html("~~foo~"), "<p>~~foo~</p>\n");
  CHECK_EQ(html("a~~b"), "<p>a~~b</p>\n");
  CHECK_EQ(html("~foo~", without(&ParseOptions::gfm)), "<p>~foo~</p>\n");
}

TEST_CASE(ext_highlight) {
  CHECK_EQ(html("==foo=="), "<p><mark>foo</mark></p>\n");
  CHECK_EQ(html("a ==b *c*== d"), "<p>a <mark>b <em>c</em></mark> d</p>\n");
  CHECK_EQ(html("==foo="), "<p>==foo=</p>\n");
  CHECK_EQ(html("===="), "<p>====</p>\n");
  CHECK_EQ(html("==foo==", without(&ParseOptions::highlight)), "<p>==foo==</p>\n");
}

TEST_CASE(ext_tables) {
  const char* kRow = "<tr>\n<td><em>x</em></td>\n<td>2</td>\n</tr>\n";
  CHECK_EQ(html("| a | b |\n| :-- | --: |\n| *x* | 2 |\n"),
           "<table>\n<thead>\n<tr>\n<th align=\"left\">a</th>\n<th align=\"right\">b</th>\n</tr>\n</thead>\n"
           "<tbody>\n" +
               std::string(kRow) + "</tbody>\n</table>\n");
  // No leading or trailing pipe, and either delimiter character.
  CHECK_EQ(html("a | b\n:- | -:\n*x* | 2\n"),
           "<table>\n<thead>\n<tr>\n<th align=\"left\">a</th>\n<th align=\"right\">b</th>\n</tr>\n</thead>\n"
           "<tbody>\n" +
               std::string(kRow) + "</tbody>\n</table>\n");
  // Short rows are padded, long rows are cut to the header.
  CHECK_EQ(html("| a | b |\n| --- | --- |\n| short |\n| 1 | 2 | 3 |\n"),
           "<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n<tbody>\n"
           "<tr>\n<td>short</td>\n<td></td>\n</tr>\n<tr>\n<td>1</td>\n<td>2</td>\n</tr>\n</tbody>\n</table>\n");
  // An escaped pipe is cell text; an unescaped one ends the cell even inside a code span.
  CHECK_EQ(html("| a \\| b |\n| --- |\n| `x\\|y` |\n"),
           "<table>\n<thead>\n<tr>\n<th>a | b</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td><code>x|y</code></td>\n</tr>\n"
           "</tbody>\n</table>\n");
  CHECK_EQ(html("| `x|y` |\n| --- |\n"), "<p>| <code>x|y</code> |\n| --- |</p>\n");
  // Split inside the backticks, each half is just text with a stray backtick.
  CHECK_EQ(html("| `a|b` |\n| --- | --- |\n"),
           "<table>\n<thead>\n<tr>\n<th>`a</th>\n<th>b`</th>\n</tr>\n</thead>\n</table>\n");
  // Nothing but a table when the options say so.
  CHECK_EQ(html("| a | b |\n| --- | --- |\n", without(&ParseOptions::gfm)),
           "<p>| a | b |\n| --- | --- |</p>\n");
  CHECK_EQ(html("| a | b |\n| --- |\n"), "<p>| a | b |\n| --- |</p>\n");
  CHECK_EQ(html("a | b\n--- | ---\n"),
           "<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n");
  CHECK_EQ(outline("| a |\n| - |\n| 1 |\n\ntext\n"), "table columns=1 rows=3 0-3\nparagraph 4-5\n");
}

TEST_CASE(ext_task_lists) {
  CHECK_EQ(html("- [ ] todo\n- [x] done\n"),
           std::string("<ul>\n<li class=\"task-list-item\">") + kCheckbox + "> todo</li>\n<li class=\"task-list-item\">" +
               kCheckbox + " checked=\"\"> done</li>\n</ul>\n");
  CHECK_EQ(html("1. [X] ordered\n"),
           std::string("<ol>\n<li class=\"task-list-item\">") + kCheckbox + " checked=\"\"> ordered</li>\n</ol>\n");
  CHECK_EQ(html("- not [ ] a task\n- [x]no space after the box\n"),
           "<ul>\n<li>not [ ] a task</li>\n<li>[x]no space after the box</li>\n</ul>\n");
  CHECK_EQ(html("- [ ] todo\n", without(&ParseOptions::gfm)), "<ul>\n<li>[ ] todo</li>\n</ul>\n");
  // A box is a property of its item, and its source range covers exactly the brackets.
  StringLineSource source("- [ ] a\n- [x] b\n");
  const Document doc = parse_markdown(source);
  const Block* first = doc.root->first_child->first_child;
  const Block* second = first->next;
  CHECK(first->checkbox == CheckboxState::Unchecked);
  CHECK(second->checkbox == CheckboxState::Checked);
  CHECK_EQ(doc.line(1).substr(second->checkbox_start, second->checkbox_end - second->checkbox_start), "[x]");
  CHECK_EQ(doc.content(*second->first_child), "b");
}

TEST_CASE(ext_bare_autolinks) {
  CHECK_EQ(html("www.example.com/path"),
           "<p><a href=\"http://www.example.com/path\">www.example.com/path</a></p>\n");
  CHECK_EQ(html("https://example.com/?a=1&b=2"),
           "<p><a href=\"https://example.com/?a=1&amp;b=2\">https://example.com/?a=1&amp;b=2</a></p>\n");
  CHECK_EQ(html("ftp://host/dir and mailto:me@example.com"),
           "<p><a href=\"ftp://host/dir\">ftp://host/dir</a> and <a href=\"mailto:me@example.com\">"
           "mailto:me@example.com</a></p>\n");
  CHECK_EQ(html("mail me@example.com now"),
           "<p>mail <a href=\"mailto:me@example.com\">me@example.com</a> now</p>\n");
  // Trailing punctuation is not part of the address.
  CHECK_EQ(html("See www.example.com."),
           "<p>See <a href=\"http://www.example.com\">www.example.com</a>.</p>\n");
  // Brackets and parentheses only stay in the link while they are balanced.
  CHECK_EQ(html("(www.example.com/x(y))"),
           "<p>(<a href=\"http://www.example.com/x(y)\">www.example.com/x(y)</a>)</p>\n");
  // Text that is already a link, code or HTML is left alone.
  CHECK_EQ(html("[link](https://example.com)"),
           "<p><a href=\"https://example.com\">link</a></p>\n");
  CHECK_EQ(html("`https://example.com`"), "<p><code>https://example.com</code></p>\n");
  CHECK_EQ(html("<a href=\"https://example.com\">x</a>"), "<p><a href=\"https://example.com\">x</a></p>\n");
  CHECK_EQ(html("www.example.com", without(&ParseOptions::gfm)), "<p>www.example.com</p>\n");
  // Parentheses stay in the address only while they are balanced.
  CHECK_EQ(html("(www.example.com/x(y))"),
           "<p>(<a href=\"http://www.example.com/x(y)\">www.example.com/x(y)</a>)</p>\n");
  // An underscore in the last two segments of the domain disqualifies it.
  CHECK_EQ(html("www.common_mark.org and http://common_mark.org/x"), "<p>www.common_mark.org and http://common_mark.org/x</p>\n");
  // No domain, no address; nor does an address start in the middle of a word.
  CHECK_EQ(html("www. http:// xwww.example.com"), "<p>www. http:// xwww.example.com</p>\n");
  // A port without a period in the host is still an address.
  CHECK_EQ(html("http://localhost:8080/"),
           "<p><a href=\"http://localhost:8080/\">http://localhost:8080/</a></p>\n");
  CHECK_EQ(html("mailto:me@example.com xmpp:me@example.com"),
           "<p><a href=\"mailto:me@example.com\">mailto:me@example.com</a> <a href=\"xmpp:me@example.com\">"
           "xmpp:me@example.com</a></p>\n");
  CHECK_EQ(html("mailto:me xmpp: x@y hello@mail+xyz.example"),
           "<p>mailto:me xmpp: x@y hello@mail+xyz.example</p>\n");
  // The underscore inside a local part is not an emphasis delimiter.
  CHECK_EQ(html("a.b-c_d@a.bc (me@example.com.)"),
           "<p><a href=\"mailto:a.b-c_d@a.bc\">a.b-c_d@a.bc</a> (<a href=\"mailto:me@example.com\">me@example.com</a>.)</p>\n");
  CHECK_EQ(html("first_last+tag@example.co.uk _emph_ a_b"),
           "<p><a href=\"mailto:first_last+tag@example.co.uk\">first_last+tag@example.co.uk</a> <em>emph</em> a_b</p>\n");
  CHECK_EQ(html("snake_case_word and _a_@b.co"), "<p>snake_case_word and <a href=\"mailto:_a_@b.co\">_a_@b.co</a></p>\n");
  // Other scripts have no spaces to stop at: the address ends at punctuation.
  CHECK_EQ(html("\xE8\xA7\x81 https://example.com/a\xEF\xBC\x8C\xE8\xB0\xA2\xE8\xB0\xA2\xE3\x80\x82"),
           "<p>\xE8\xA7\x81 <a href=\"https://example.com/a\">https://example.com/a</a>\xEF\xBC\x8C\xE8\xB0\xA2\xE8\xB0\xA2\xE3\x80\x82</p>\n");
  // ... but may itself be written in them.
  CHECK_EQ(html("\xE8\xA7\x81 https://zh.wikipedia.org/wiki/\xE4\xB8\xAD\xE6\x96\x87 \xE6\x9D\xA1\xE7\x9B\xAE"),
           "<p>\xE8\xA7\x81 <a href=\"https://zh.wikipedia.org/wiki/%E4%B8%AD%E6%96%87\">https://zh.wikipedia.org/wiki/\xE4\xB8\xAD\xE6\x96\x87</a> \xE6\x9D\xA1\xE7\x9B\xAE</p>\n");
  // In the text that stands in for an image an address is just words.
  CHECK_EQ(html("![www.example.com](x)"), "<p><img src=\"x\" alt=\"www.example.com\" /></p>\n");
}

TEST_CASE(ext_front_matter) {
  const std::string text = "---\ntitle: Hello\n tags: [a, b]\n---\n# Heading\n";
  CHECK_EQ(outline(text), "front_matter 0-4\nheading 1 4-5\n");
  CHECK_EQ(html(text), "<h1>Heading</h1>\n");
  StringLineSource source(text);
  const Document doc = parse_markdown(source);
  CHECK_EQ(doc.content(*doc.root->first_child), "title: Hello\n tags: [a, b]");

  CHECK_EQ(outline("---\n...\n"), "front_matter 0-2\n");
  // Only `---` opens it.
  CHECK_EQ(outline("...\ntitle: x\n...\n"), "paragraph 0-3\n");
  // Only the very first line can open it, and it must be closed.
  CHECK_EQ(outline("\n---\nx: 1\n---\n"), "thematic_break 1-2\nheading 2 setext 2-4\n");
  CHECK_EQ(outline("---\ntitle: x\n"), "thematic_break 0-1\nparagraph 1-2\n");
  CHECK_EQ(outline("# H\n---\nx: 1\n---\n"), "heading 1 0-1\nthematic_break 1-2\nheading 2 setext 2-4\n");
  CHECK_EQ(outline("---\nx: 1\n---\n", without(&ParseOptions::front_matter)),
           "thematic_break 0-1\nheading 2 setext 1-3\n");
}

TEST_CASE(ext_math) {
  CHECK_EQ(html("Euler's $e^{i\\pi} + 1 = 0$ identity."),
           "<p>Euler's <span class=\"zmora-math\">$e^{i\\pi} + 1 = 0$</span> identity.</p>\n");
  CHECK_EQ(html("$$x^2$$"), "<div class=\"zmora-math-block\">\n$$\nx^2\n$$\n</div>\n");
  CHECK_EQ(html("  $$\na + b\n  $$\n"),
           "<div class=\"zmora-math-block\">\n$$\na + b\n$$\n</div>\n");
  // The markers hug the formula; a price stays a price.
  CHECK_EQ(html("$ x$"), "<p>$ x$</p>\n");
  CHECK_EQ(html("$x $"), "<p>$x $</p>\n");
  CHECK_EQ(html("$5 and $10"), "<p>$5 and $10</p>\n");
  // A `$$` on its own line opens a block even before anything closes it.
  CHECK_EQ(html("$$"), "<div class=\"zmora-math-block\">\n$$\n\n$$\n</div>\n");
  CHECK_EQ(html("\\$5 and $x$"), "<p>$5 and <span class=\"zmora-math\">$x$</span></p>\n");
  // Code wins over the dollar signs inside it.
  CHECK_EQ(html("`$x$` and **$y$**"),
           "<p><code>$x$</code> and <strong><span class=\"zmora-math\">$y$</span></strong></p>\n");
  CHECK_EQ(html("$x$", without(&ParseOptions::math)), "<p>$x$</p>\n");
  CHECK_EQ(html("$$x$$\n", without(&ParseOptions::math)), "<p>$$x$$</p>\n");
  // A math block that is never closed takes the rest of the document.
  CHECK_EQ(outline("$$\n\\int_0^1 x dx\n"), "math 0-2\n");
  // The closer may be indented like the opener.
  StringLineSource source("- item\n\n  $$\n  y\n  $$\n");
  const Document doc = parse_markdown(source);
  const Block* math = doc.root->first_child->first_child->last_child;
  CHECK(math->type == BlockType::MathBlock);
  CHECK(math->closed);
  CHECK_EQ(doc.content(*math), "y");
}

TEST_CASE(ext_footnotes) {
  const std::string arrow = "\xE2\x86\xA9\xEF\xB8\x8E";  // the back-reference arrow
  const std::string list_open = "<div class=\"zmora-footnotes\">\n<hr />\n<ol>\n";
  const auto note = [&](std::string_view label, std::string_view blocks) {
    std::string out = "<li id=\"zmora-fn-";
    out += label;
    out += "\">\n";
    out += blocks;
    out += "<a href=\"#zmora-fnref-";
    out += label;
    out += "\" class=\"zmora-footnote-backref\">";
    out += arrow;
    out += "</a></li>\n";
    return out;
  };
  CHECK_EQ(html("A note[^1] and another[^two].\n\n[^1]: First.\n[^two]: Second.\n"),
           std::string("<p>A note<sup class=\"zmora-footnote-ref\"><a href=\"#zmora-fn-1\" id=\"zmora-fnref-1\">1</a></sup> and "
                       "another<sup class=\"zmora-footnote-ref\"><a href=\"#zmora-fn-two\" id=\"zmora-fnref-two\">2</a></sup>.</p>\n") +
               list_open + note("1", "<p>First.</p>\n") + note("two", "<p>Second.</p>\n") + "</ol>\n</div>\n");

  // Indented continuation blocks belong to the note, whatever they are.
  CHECK_EQ(html("Ref[^a]\n\n[^a]: First.\n\n    Second *line*.\n\n    - list\n    - items\n\n    ```\n    code\n    ```\n"),
           std::string("<p>Ref<sup class=\"zmora-footnote-ref\"><a href=\"#zmora-fn-a\" id=\"zmora-fnref-a\">1</a></sup></p>\n") +
               list_open +
               note("a", "<p>First.</p>\n<p>Second <em>line</em>.</p>\n<ul>\n<li>list</li>\n<li>items</li>\n</ul>\n"
                        "<pre><code>code\n</code></pre>\n") +
               "</ol>\n</div>\n");
  // A line without indentation continues the note's first paragraph, as anywhere else.
  CHECK_EQ(html("Ref[^a]\n\n[^a]: First line\ncontinued\n\nAfter.\n"),
           std::string("<p>Ref<sup class=\"zmora-footnote-ref\"><a href=\"#zmora-fn-a\" id=\"zmora-fnref-a\">1</a></sup></p>\n") +
               "<p>After.</p>\n" + list_open + note("a", "<p>First line\ncontinued</p>\n") + "</ol>\n</div>\n");
  // A definition leaves the flow where it stood, and it ends an open paragraph.
  CHECK_EQ(outline("a\n[^n]: note\n\nb\n"), "paragraph 0-1\nfootnote_def 1-2\n  paragraph 1-2\nparagraph 3-4\n");
  // Definitions inside other containers still count.
  CHECK_EQ(outline("> Quote[^q]\n>\n> [^q]: In a quote.\n\nText\n"),
           "blockquote 0-3\n  paragraph 0-1\n  footnote_def 2-3\n    paragraph 2-3\nparagraph 4-5\n");
  CHECK_EQ(html("Ref[^a]\n\n[^a]: In the body.\n", without(&ParseOptions::footnotes)),
           "<p>Ref[^a]</p>\n<p>[^a]: In the body.</p>\n");
}

TEST_CASE(ext_table_of_contents) {
  CHECK_EQ(html("[TOC]\n\n# One\n\n## Two\n\n### Three\n\n# Four\n"),
           "<nav class=\"zmora-toc\">\n<ul>\n<li>One<ul>\n<li>Two<ul>\n<li>Three</li>\n</ul>\n</li>\n</ul>\n</li>\n"
           "<li>Four</li>\n</ul>\n</nav>\n<h1>One</h1>\n<h2>Two</h2>\n<h3>Three</h3>\n<h1>Four</h1>\n");
  CHECK_EQ(html("[TOC]\n"), "<nav class=\"zmora-toc\">\n</nav>\n");
  CHECK_EQ(html("# *A* title\n\n[toc]\n"),
           "<h1><em>A</em> title</h1>\n<nav class=\"zmora-toc\">\n<ul>\n<li><em>A</em> title</li>\n</ul>\n</nav>\n");
  // Anywhere else it is plain text.
  CHECK_EQ(html("see [TOC] here\n"), "<p>see [TOC] here</p>\n");
  CHECK_EQ(html("[TOC]\n", without(&ParseOptions::toc)), "<p>[TOC]</p>\n");
}

TEST_CASE(ext_alerts) {
  CHECK_EQ(html("> [!NOTE]\n> Useful **info**.\n"),
           "<div class=\"zmora-alert zmora-alert-note\">\n<p class=\"zmora-alert-title\">Note</p>\n<p>Useful "
           "<strong>info</strong>.</p>\n</div>\n");
  CHECK_EQ(html("> [!warning]  \n> Careful.\n"),
           "<div class=\"zmora-alert zmora-alert-warning\">\n<p class=\"zmora-alert-title\">Warning</p>\n<p>Careful.</p>\n"
           "</div>\n");
  CHECK_EQ(html("> [!TIP]\n> Try this.\n>\n> And this.\n"),
           "<div class=\"zmora-alert zmora-alert-tip\">\n<p class=\"zmora-alert-title\">Tip</p>\n<p>Try this.</p>\n"
           "<p>And this.</p>\n</div>\n");
  // Only the first line of a quote can carry the marker, and only a known kind.
  CHECK_EQ(html("> Text\n> [!NOTE]\n"), "<blockquote>\n<p>Text\n[!NOTE]</p>\n</blockquote>\n");
  CHECK_EQ(html("> [!CUSTOM]\n> Text\n"), "<blockquote>\n<p>[!CUSTOM]\nText</p>\n</blockquote>\n");
  CHECK_EQ(html("> [!NOTE]\n> Text\n", without(&ParseOptions::github_alerts)),
           "<blockquote>\n<p>[!NOTE]\nText</p>\n</blockquote>\n");
  CHECK_EQ(outline("> [!Caution]\n> a\n\n> quote\n"),
           "blockquote alert=caution 0-2\n  paragraph 1-2\nblockquote 3-4\n  paragraph 3-4\n");
}
