#include "md_view.h"

#include <algorithm>
#include <utility>

#include "md_parse_impl.h"
#include "utf8.h"

namespace zmora {

namespace {

struct Span {
  uint32_t start;
  uint32_t end;
  bool shown;     // syntax the caret is in: kept, and marked as revealed
  bool leading;   // the marker before the construct's text; else the one after it
};

struct Event {
  uint32_t offset;
  uint32_t node;
  bool enter;
};

// Kind of text a node's own range is made of; 0 for plain text.
uint32_t style_of(const InlineNode& node) {
  switch (node.type) {
    case InlineType::Emphasis: return kViewItalic;
    case InlineType::Strong: return kViewBold;
    case InlineType::Strikethrough: return kViewStrike;
    case InlineType::Highlight: return kViewHighlight;
    case InlineType::Code: return kViewCode;
    case InlineType::Link: return kViewLink;
    case InlineType::Math: return kViewMath;
    case InlineType::Image: return kViewImage;
    case InlineType::FootnoteRef: return kViewFootnote;
    case InlineType::RawHtml: return kViewHtml;
    case InlineType::Literal: return kViewLiteral;
    case InlineType::Autolink: return kViewLink;
    default: return 0;
  }
}

// Whether the node carries its target in ViewRun::node.
bool carries_target(const InlineNode& node) {
  return node.type == InlineType::Link || node.type == InlineType::Image ||
         (node.type == InlineType::Autolink && node.delimiter_length >= md::kAutolinkBare);
}

// The ranges of the node that are syntax only (markers, delimiters, a link's target).
void marker_ranges(const InlineNode& node, std::vector<Span>& out) {
  const auto add = [&](uint32_t start, uint32_t end, bool leading) {
    if (start != kNone && end > start) out.push_back(Span{start, end, false, leading});
  };
  switch (node.type) {
    case InlineType::Emphasis:
    case InlineType::Strong:
    case InlineType::Strikethrough:
    case InlineType::Highlight:
      add(node.open_start, node.open_end, true);
      add(node.close_start, node.close_end, false);
      break;
    case InlineType::Code:
    case InlineType::Link:
      add(node.start, node.content_start, true);
      add(node.content_end, node.end, false);
      break;
    case InlineType::Autolink:
      if (node.delimiter_length < md::kAutolinkBare) {
        add(node.start, node.content_start, true);
        add(node.content_end, node.end, false);
      }
      break;
    default:
      break;
  }
}

// Walks the tree below `first` and gathers what is syntax and where styles begin and end.
void collect(const std::vector<InlineNode>& inlines, uint32_t first, uint32_t focus, std::vector<Span>& syntax,
             std::vector<Event>& events) {
  std::vector<uint32_t> stack;
  if (first != kNone) stack.push_back(first);
  while (!stack.empty()) {
    const uint32_t index = stack.back();
    stack.pop_back();
    const InlineNode& node = inlines[index];
    const uint32_t style = style_of(node);
    if (style != 0) {
      const bool whole = node.type == InlineType::Math || node.type == InlineType::Image ||
                         node.type == InlineType::RawHtml || node.type == InlineType::FootnoteRef ||
                         node.type == InlineType::Literal ||
                         (node.type == InlineType::Autolink && node.delimiter_length >= md::kAutolinkBare);
      const uint32_t from = whole ? node.start : node.content_start;
      const uint32_t to = whole ? node.end : node.content_end;
      if (to > from) {
        events.push_back(Event{from, index, true});
        events.push_back(Event{to, index, false});
      }
    }
    const bool holds_caret = focus != kNone && node.start < focus && focus < node.end;
    const size_t before = syntax.size();
    marker_ranges(node, syntax);
    if (holds_caret) {
      for (size_t i = before; i < syntax.size(); ++i) syntax[i].shown = true;
    }
    if (node.next != kNone) stack.push_back(node.next);
    // Children go on the stack in reverse so that they come off in order.
    for (uint32_t child = node.last_child; child != kNone; child = inlines[child].prev) stack.push_back(child);
  }
  std::sort(syntax.begin(), syntax.end(), [](const Span& a, const Span& b) { return a.start < b.start; });
  // At one offset, styles end before the next ones begin.
  std::sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
    return a.offset != b.offset ? a.offset < b.offset : (a.enter == b.enter ? a.node < b.node : !a.enter);
  });
}

}  // namespace

size_t BlockView::to_display(uint32_t content_offset) const {
  if (offsets.empty()) return 0;
  const auto it = std::lower_bound(offsets.begin(), offsets.end(), content_offset);
  if (it == offsets.end()) return offsets.size() - 1;
  if (*it == content_offset || it == offsets.begin()) return static_cast<size_t>(it - offsets.begin());
  // Inside syntax that is left out: the nearer boundary wins, and the one before on a tie.
  const size_t after = static_cast<size_t>(it - offsets.begin());
  if (*it - content_offset < content_offset - *(it - 1)) return after;
  return after - 1;
}

uint32_t BlockView::to_content(size_t display_offset) const {
  if (offsets.empty()) return 0;
  return offsets[std::min(display_offset, offsets.size() - 1)];
}

BlockView make_block_view(std::string_view text, const std::vector<InlineNode>& inlines, uint32_t first, uint32_t from,
                          uint32_t to, uint32_t focus) {
  BlockView view;
  const uint32_t end = std::min<uint32_t>(to, static_cast<uint32_t>(text.size()));
  from = std::min(from, end);
  if (first == kNone || from == end) {
    view.offsets.push_back(from);
    return view;
  }

  std::vector<Span> syntax;
  std::vector<Event> events;
  collect(inlines, first, focus, syntax, events);

  uint32_t flags = 0;
  std::vector<uint32_t> targets;  // stack of link and image nodes that are open
  const auto open_run = [&](uint32_t start, uint32_t extra) {
    const uint32_t node = targets.empty() ? kNone : targets.back();
    if (!view.runs.empty() && view.runs.back().flags == (flags | extra) && view.runs.back().node == node) return;
    view.runs.push_back(ViewRun{start, start, flags | extra, node});
  };

  size_t next_syntax = 0;
  size_t next_event = 0;
  uint32_t pos = from;
  while (pos < end) {
    while (next_event < events.size() && events[next_event].offset <= pos) {
      const Event& event = events[next_event++];
      const InlineNode& node = inlines[event.node];
      const uint32_t style = style_of(node);
      if (event.enter) {
        flags |= style;
        if (carries_target(node)) targets.push_back(event.node);
      } else {
        flags &= ~style;
        if (!targets.empty() && targets.back() == event.node) targets.pop_back();
      }
    }
    while (next_syntax < syntax.size() && syntax[next_syntax].end <= pos) ++next_syntax;

    uint32_t next = end;
    const Span* inside = nullptr;  // the syntax the sweep is currently in
    if (next_syntax < syntax.size()) {
      const Span& span = syntax[next_syntax];
      if (span.start <= pos) {
        inside = &span;
        next = std::min(next, span.end);
      } else {
        next = std::min(next, span.start);
      }
    }
    if (next_event < events.size()) next = std::min(next, events[next_event].offset);
    if (!inside) {
      const uint32_t shown_from = static_cast<uint32_t>(view.text.size());
      view.text.append(text, pos, next - pos);
      for (uint32_t i = pos; i < next; i += static_cast<uint32_t>(utf8_seq_len(static_cast<unsigned char>(text[i])))) {
        view.offsets.push_back(i);
      }
      open_run(shown_from, 0u);
      view.runs.back().end = static_cast<uint32_t>(view.text.size());
    } else if (inside->shown) {
      const uint32_t shown_from = static_cast<uint32_t>(view.text.size());
      view.text.append(text, pos, next - pos);
      for (uint32_t i = pos; i < next; i += static_cast<uint32_t>(utf8_seq_len(static_cast<unsigned char>(text[i])))) {
        view.offsets.push_back(i);
      }
      open_run(shown_from, kViewRevealed);
      view.runs.back().end = static_cast<uint32_t>(view.text.size());
    } else {
      Concealed& concealed = view.concealed.emplace_back();
      concealed.start = pos;
      concealed.end = next;
      concealed.leading = inside->leading;
    }
    pos = next;
  }
  view.offsets.push_back(end);
  return view;
}

}  // namespace zmora
