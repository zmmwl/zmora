#include <cstdio>
#include <string>
#include <vector>

#include "md_parse_impl.h"

namespace zmora {

namespace {

// Runs `visit` on every block in document order without recursion, so deeply nested
// documents cannot exhaust the stack.
template <class Visitor>
void walk_blocks(Document& doc, Visitor visit) {
  std::vector<Block*> stack;
  for (Block* block = doc.root->first_child; block || !stack.empty();) {
    if (!block) {
      block = stack.back()->next;
      stack.pop_back();
      continue;
    }
    visit(*block);
    if (block->first_child) {
      stack.push_back(block);
      block = block->first_child;
    } else {
      block = block->next;
    }
  }
}

}  // namespace

Document parse_markdown(const LineSource& source, const ParseOptions& options) {
  Document doc;
  doc.source = &source;
  doc.options = options;
  md::parse_blocks(doc, options);
  walk_blocks(doc, [&](Block& block) {
    switch (block.type) {
      case BlockType::Heading:
        doc.headings.push_back(&block);
        break;
      case BlockType::Paragraph:
      case BlockType::Table:
        break;
      default:
        return;
    }
    md::parse_inlines(doc, block);
  });
  return doc;
}

namespace {

const char* block_name(const Block& block) {
  switch (block.type) {
    case BlockType::Document: return "document";
    case BlockType::Paragraph: return "paragraph";
    case BlockType::Heading: return "heading";
    case BlockType::ThematicBreak: return "thematic_break";
    case BlockType::CodeBlock: return "code";
    case BlockType::Blockquote: return "blockquote";
    case BlockType::List: return "list";
    case BlockType::ListItem: return "item";
    case BlockType::HtmlBlock: return "html";
    case BlockType::Table: return "table";
    case BlockType::MathBlock: return "math";
    case BlockType::FrontMatter: return "front_matter";
    case BlockType::FootnoteDef: return "footnote_def";
    case BlockType::Toc: return "toc";
  }
  return "?";
}

const char* alert_name(AlertKind kind) {
  switch (kind) {
    case AlertKind::Note: return "note";
    case AlertKind::Tip: return "tip";
    case AlertKind::Important: return "important";
    case AlertKind::Warning: return "warning";
    case AlertKind::Caution: return "caution";
    case AlertKind::None: break;
  }
  return "";
}

}  // namespace

std::string block_outline(const Document& doc) {
  std::string out;
  std::vector<const Block*> stack;
  size_t depth = 0;
  const Block* block = doc.root->first_child;
  while (block || !stack.empty()) {
    if (!block) {
      block = stack.back()->next;
      stack.pop_back();
      --depth;
      continue;
    }
    out.append(depth * 2, ' ');
    out += block_name(*block);
    char buffer[96];
    switch (block->type) {
      case BlockType::Heading:
        std::snprintf(buffer, sizeof buffer, " %d%s", block->heading_level, block->setext ? " setext" : "");
        out += buffer;
        break;
      case BlockType::CodeBlock:
        if (block->fenced) {
          std::snprintf(buffer, sizeof buffer, " fenced '%c' x%d lang=\"%s\"", block->fence_char, block->fence_length,
                        doc.code_language(*block).c_str());
        } else {
          std::snprintf(buffer, sizeof buffer, " indented");
        }
        out += buffer;
        break;
      case BlockType::Blockquote:
        if (block->alert != AlertKind::None) {
          std::snprintf(buffer, sizeof buffer, " alert=%s", alert_name(block->alert));
          out += buffer;
        }
        break;
      case BlockType::List:
        std::snprintf(buffer, sizeof buffer, " %s '%c' start=%u %s", block->list_kind == ListKind::Bullet ? "bullet" : "ordered",
                      block->list_marker, block->start_number, block->tight ? "tight" : "loose");
        out += buffer;
        break;
      case BlockType::ListItem:
        if (block->checkbox != CheckboxState::None) out += block->checkbox == CheckboxState::Checked ? " [x]" : " [ ]";
        break;
      case BlockType::Table:
        std::snprintf(buffer, sizeof buffer, " columns=%u rows=%zu", block->columns, block->rows.size());
        out += buffer;
        break;
      case BlockType::Paragraph:
        if (block->defs_end > 0) {
          std::snprintf(buffer, sizeof buffer, " defs=%u%s", block->defs_end, block->defs_only ? " only" : "");
          out += buffer;
        }
        break;
      default:
        break;
    }
    std::snprintf(buffer, sizeof buffer, " %zu-%zu\n", block->line_start, block->line_end);
    out += buffer;

    if (block->first_child) {
      stack.push_back(block);
      ++depth;
      block = block->first_child;
    } else {
      block = block->next;
    }
  }
  return out;
}

}  // namespace zmora
