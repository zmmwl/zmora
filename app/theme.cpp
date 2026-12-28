#include <cstdint>

#include "theme.h"

namespace zmora {

namespace {

D2D1_COLOR_F rgb(uint32_t value) {
  return D2D1_COLOR_F{static_cast<float>((value >> 16) & 0xFF) / 255.0f, static_cast<float>((value >> 8) & 0xFF) / 255.0f,
                      static_cast<float>(value & 0xFF) / 255.0f, 1.0f};
}

}  // namespace

Theme light_theme() { return Theme(); }

Theme dark_theme() {
  Theme theme;
  theme.dark = true;
  theme.window = rgb(0x1B1D23);
  theme.page = rgb(0x282C34);
  theme.page_edge = rgb(0x181A1F);
  theme.text = rgb(0xABB2BF);
  theme.heading = rgb(0xFFFFFF);
  theme.dim = rgb(0x7F848E);
  theme.link = rgb(0x61AFEF);
  theme.code_text = rgb(0xABB2BF);
  theme.code_back = rgb(0x21252B);
  theme.code_edge = rgb(0x181A1F);
  theme.inline_code_back = D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 0.08f};
  theme.quote_text = rgb(0x7F848E);
  theme.quote_bar = rgb(0x4B5263);
  theme.rule = rgb(0x3E4451);
  theme.table_edge = rgb(0x3E4451);
  theme.table_head = rgb(0x2F323A);
  theme.math = rgb(0xC678DD);
  theme.image = rgb(0x98C379);
  theme.source = rgb(0xE06C75);
  theme.revealed = rgb(0x9DA5B4);
  theme.revealed_back = D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 0.07f};
  theme.highlight = D2D1_COLOR_F{0.90f, 0.76f, 0.48f, 0.30f};
  theme.selection = D2D1_COLOR_F{0.24f, 0.56f, 0.97f, 0.38f};
  theme.caret = rgb(0xFFFFFF);
  theme.scrollbar = D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 0.22f};
  theme.scrollbar_hot = D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 0.42f};
  theme.status_text = rgb(0x9DA5B4);
  return theme;
}

}  // namespace zmora
