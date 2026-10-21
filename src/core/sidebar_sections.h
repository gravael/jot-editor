#ifndef JOT_MODEL_SIDEBAR_SECTIONS_H
#define JOT_MODEL_SIDEBAR_SECTIONS_H

#include <algorithm>

// The left column is one section -- the explorer tree -- with the sidebar's
// footer kept on the column's last row. The tree starts on the column's own
// first row: there is no header row above it. The geometry is computed here,
// once, so the painter, the mouse hit-test and the keyboard walk cannot
// disagree about where the list sits or how many rows it shows.
namespace jot_sidebar
{
  // The explorer's share of the column. `y` is -1 when the column has no room
  // for it at all. A collapsed tree keeps its pinned root row (the row that
  // reopens it) and shows nothing under it, so `h` is 1 rather than 0.
  struct SectionLayout
  {
    int y = -1;
    int h = 0;
  };

  struct Layout
  {
    SectionLayout explorer;
    int footer_y = -1;
  };

  // `top`/`height` is the side column, `explorer_open` whether the tree is
  // expanded, and `show_footer` whether the column's last row is the footer.
  // The tree takes everything the footer leaves: it is the column's only list,
  // and the painter clamps it to the rows it actually has.
  inline Layout compute(int top, int height, bool explorer_open, bool show_footer)
  {
    Layout layout;
    if (height <= 0)
    {
      return layout;
    }
    const int last = top + height - 1;
    layout.footer_y = show_footer ? last : -1;
    const int budget = height - (show_footer ? 1 : 0);
    if (budget <= 0)
    {
      return layout;
    }

    layout.explorer.y = top;
    layout.explorer.h = explorer_open ? budget : 1;
    return layout;
  }

  // The data-row index a click on row `y` lands on: -1 is the pinned root row,
  // -2 means "not in this section".
  inline int index_in_section(const SectionLayout &section, int y)
  {
    if (section.y < 0 || y < section.y || y >= section.y + section.h)
    {
      return -2;
    }
    return y - section.y;
  }
} // namespace jot_sidebar

#endif // JOT_MODEL_SIDEBAR_SECTIONS_H
