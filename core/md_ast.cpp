#include "md_ast.h"

#include <algorithm>

#include "md_parse_impl.h"

namespace zmora {

namespace {

// End of a content line after its trailing part has been trimmed.
size_t content_line_end(const Block& block, const std::string_view raw, size_t index) {
  const size_t last = block.content_line_count - 1;
  size_t end = raw.size();
  if (index == last) {
    const size_t trimmed = raw.size() >= block.trim_end ? raw.size() - block.trim_end : 0;
    end = trimmed;
  }
  const size_t start = std::min<size_t>(block.content_prefix(index), raw.size());
  return std::max(start, end);
}

}  // namespace

StringLineSource::StringLineSource(std::string_view text) : text_(text) {
  size_t start = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\n') {
      starts_.push_back(start);
      start = i + 1;
    }
  }
  starts_.push_back(start);
}

std::string_view StringLineSource::line(size_t index) const {
  size_t end = index + 1 < starts_.size() ? starts_[index + 1] - 1 : text_.size();
  if (end > starts_[index] && text_[end - 1] == '\r') --end;
  return text_.substr(starts_[index], end - starts_[index]);
}

Block* Document::create_block(BlockType type, Block* parent) {
  arena.push_back(std::make_unique<Block>());
  Block* block = arena.back().get();
  block->type = type;
  block->parent = parent;
  if (parent) {
    block->prev = parent->last_child;
    if (parent->last_child) {
      parent->last_child->next = block;
    } else {
      parent->first_child = block;
    }
    parent->last_child = block;
  }
  return block;
}

void Document::append_content(const Block& block, std::string& out) const {
  for (size_t i = 0; i < block.content_line_count; ++i) {
    if (i > 0) out.push_back('\n');
    const std::string_view raw = line(block.content_line_start + i);
    const size_t start = std::min<size_t>(block.content_prefix(i), raw.size());
    out.append(block.content_leading_spaces(i), ' ');
    out.append(raw.substr(start, content_line_end(block, raw, i) - start));
  }
}

std::string Document::content(const Block& block) const {
  std::string out;
  out.reserve(block.content_length);
  append_content(block, out);
  return out;
}

TextPos Document::content_pos(const Block& block, size_t offset) const {
  for (size_t i = 0; i < block.content_line_count; ++i) {
    const std::string_view raw = line(block.content_line_start + i);
    const size_t start = std::min<size_t>(block.content_prefix(i), raw.size());
    const size_t leading = block.content_leading_spaces(i);
    const size_t length = leading + content_line_end(block, raw, i) - start;
    if (offset <= length) {
      return TextPos(block.content_line_start + i, start + std::max(offset, leading) - leading);
    }
    offset -= length + 1;
  }
  if (block.content_line_count == 0) return TextPos(block.line_start, 0);
  return TextPos(block.content_line_start + block.content_line_count - 1, line(block.content_line_start + block.content_line_count - 1).size());
}

size_t Document::content_offset(const Block& block, TextPos pos) const {
  if (block.content_line_count == 0) return 0;
  size_t index = pos.line <= block.content_line_start ? 0 : pos.line - block.content_line_start;
  if (index >= block.content_line_count) return block.content_length;
  size_t offset = 0;
  for (size_t i = 0; i < index; ++i) {
    const std::string_view raw = line(block.content_line_start + i);
    const size_t start = std::min<size_t>(block.content_prefix(i), raw.size());
    offset += block.content_leading_spaces(i) + content_line_end(block, raw, i) - start + 1;
  }
  // Columns before the text belong to the containers. Where the text begins, so do the
  // spaces that a cut tab contributed.
  const size_t prefix = block.content_prefix(index);
  if (pos.col < prefix) return offset;
  const uint32_t leading = block.content_leading_spaces(index);
  if (pos.col == prefix) return offset + leading;
  const std::string_view raw = line(pos.line);
  const size_t end = content_line_end(block, raw, index);
  return offset + leading + std::min(pos.col, end) - prefix;
}

std::string Document::code_language(const Block& block) const {
  const std::string_view raw = line(block.line_start);
  const size_t start = std::min<size_t>(block.info_start, raw.size());
  const size_t end = std::min<size_t>(block.info_end, raw.size());
  const std::string_view info = raw.substr(start, end - start);
  size_t word_end = 0;
  while (word_end < info.size() && info[word_end] != ' ' && info[word_end] != '\t') ++word_end;
  return md::decode_plain(info.substr(0, word_end));
}

const Block* Document::find_footnote(std::string_view label) const {
  for (const Block* def : footnotes) {
    const std::string_view raw = line(def->line_start);
    if (def->label_end <= raw.size() && raw.substr(def->label_start, def->label_end - def->label_start) == label) {
      return def;
    }
  }
  return nullptr;
}

}  // namespace zmora
