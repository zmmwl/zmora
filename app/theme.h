#pragma once

#include <d2d1.h>

namespace zmora {

// Colors and measures of the page. Sizes are in DIPs, which are pixels at 100%
// scaling; one em is `font_size`.
struct Theme {
  bool dark = false;
  D2D1_COLOR_F window{0.94f, 0.95f, 0.96f, 1.0f};     // around the page
  D2D1_COLOR_F page{1.0f, 1.0f, 1.0f, 1.0f};
  D2D1_COLOR_F page_edge{0.88f, 0.89f, 0.91f, 1.0f};
  D2D1_COLOR_F text{0.2f, 0.2f, 0.2f, 1.0f};
  D2D1_COLOR_F heading{0.07f, 0.07f, 0.07f, 1.0f};
  D2D1_COLOR_F dim{0.58f, 0.6f, 0.63f, 1.0f};         // markers and what is secondary
  D2D1_COLOR_F link{0.26f, 0.51f, 0.77f, 1.0f};
  D2D1_COLOR_F code_text{0.14f, 0.16f, 0.18f, 1.0f};
  D2D1_COLOR_F code_back{0.965f, 0.973f, 0.98f, 1.0f};
  D2D1_COLOR_F code_edge{0.882f, 0.894f, 0.91f, 1.0f};
  D2D1_COLOR_F inline_code_back{0.106f, 0.122f, 0.137f, 0.06f};
  D2D1_COLOR_F quote_text{0.416f, 0.451f, 0.49f, 1.0f};
  D2D1_COLOR_F quote_bar{0.875f, 0.886f, 0.898f, 1.0f};
  D2D1_COLOR_F rule{0.875f, 0.886f, 0.898f, 1.0f};
  D2D1_COLOR_F table_edge{0.875f, 0.886f, 0.898f, 1.0f};
  D2D1_COLOR_F table_head{0.965f, 0.973f, 0.98f, 1.0f};
  D2D1_COLOR_F math{0.44f, 0.26f, 0.76f, 1.0f};
  D2D1_COLOR_F image{0.13f, 0.53f, 0.23f, 1.0f};
  D2D1_COLOR_F source{0.64f, 0.08f, 0.08f, 1.0f};      // raw HTML and what gives no output
  D2D1_COLOR_F revealed{0.47f, 0.51f, 0.59f, 1.0f};    // syntax of the construct the caret is in
  D2D1_COLOR_F revealed_back{0.0f, 0.0f, 0.0f, 0.045f};
  D2D1_COLOR_F highlight{1.0f, 0.86f, 0.0f, 0.45f};
  D2D1_COLOR_F selection{0.7f, 0.84f, 1.0f, 0.6f};
  D2D1_COLOR_F caret{0.13f, 0.13f, 0.13f, 1.0f};
  D2D1_COLOR_F scrollbar{0.0f, 0.0f, 0.0f, 0.22f};
  D2D1_COLOR_F scrollbar_hot{0.0f, 0.0f, 0.0f, 0.42f};
  D2D1_COLOR_F status_text{0.42f, 0.44f, 0.47f, 1.0f};

  float font_size = 16.0f;
  float line_height = 1.6f;   // of body text, in em
  float page_width = 900.0f;  // of the column the text is set in
  float page_padding = 40.0f;
  float indent = 2.0f;        // one list level or one quote, in em
};

Theme light_theme();
Theme dark_theme();

}  // namespace zmora
