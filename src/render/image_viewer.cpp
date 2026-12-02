// The picture an image tab shows, drawn inside the pane that holds it.
#include "core/editor.h"
#include "lua/api/api.h"
#include <algorithm>

void Editor::render_image_viewer(const SplitPane &pane)
{
  if (pane.h <= 0)
    return;

  // Live inside the pane the image tab belongs to, the way any other file's
  // contents do: a window-wide panel reads as an overlay sitting over the
  // explorer. The cell grid starts under the pane's tab strip and stops above
  // its bottom edge, matching render_buffer_content.
  int area_x = pane.x;
  int area_y = pane_content_top(pane);
  int area_w = std::max(1, pane.w);
  int area_h = pane_viewport_h(pane);
  if (area_h <= 0)
    return;

  if (show_minimap && area_w > 20)
  {
    area_w = std::max(1, area_w - minimap_width);
  }

  image_viewer.set_cell_pixel_size(ui->cell_pixel_width(), ui->cell_pixel_height());
  int img_w = 0;
  int img_h = 0;
  if (image_viewer.uses_real_graphics())
  {
    // The panel is the picture's own box plus its padding -- a column either
    // side, a row for the caption above and one below -- so the placement lands
    // exactly on the box the picture asked for. That box is the file's own
    // resolution, measured through the terminal's cell size, until it does not
    // fit the pane (see ImageViewer::natural_box); sizing the panel to a
    // fraction of the pane instead is what drew every picture scaled up over
    // it.
    const int max_box_w = std::max(1, area_w - 2);
    const int max_box_h = std::max(1, area_h - 3);
    int box_w = max_box_w;
    int box_h = max_box_h;
    image_viewer.natural_box(max_box_w, max_box_h, box_w, box_h);
    img_w = std::clamp(box_w + 2, 1, area_w);
    img_h = std::clamp(box_h + 3, 1, area_h);
  }
  else
  {
    // The cell-art preview is drawn text, not a picture, so it keeps the roomy
    // panel a pane can give it: the art block is tens of rows tall and a panel
    // hugging the file's own size would clip most of it away. A placement that
    // resolved to this path (no conversion helper, nothing to convert) lands
    // here on the frame after it failed, when the pane grows to hold the art.
    img_w = std::clamp(area_w * 3 / 4, std::min(area_w, 40), area_w);
    img_h = std::clamp(area_h * 3 / 4, std::min(area_h, 12), area_h);
  }
  int img_x = area_x + std::max(0, (area_w - img_w) / 2);
  int img_y = area_y + std::max(0, (area_h - img_h) / 2);

  image_viewer.render(img_x, img_y, img_w, img_h, theme.fg_image_border, theme.bg_image_border);

  lua_api->emit_image_view(area_x, area_y, area_w, area_h);
}
