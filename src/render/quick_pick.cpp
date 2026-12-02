#include "core/editor.h"
#include "lua/api/api.h"

#include <algorithm>

void Editor::render_quick_pick()
{
  if (!show_quick_pick)
  {
    return;
  }

  int screen_w = ui->get_render_width();
  int screen_h = ui->get_height();

  // Modal overlay: dim the editor underneath, matching the palette / popup /
  // LSP manager treatment, then draw the panel on top.
  ui->dim_rect({0, 0, screen_w, screen_h});

  int w = std::min(std::max(56, screen_w - 10), 112);
  int h = std::min(std::max(12, screen_h - 8), 26);
  if (screen_w < 62)
  {
    w = std::max(22, screen_w - 2);
  }
  if (screen_h < 16)
  {
    h = std::max(8, screen_h - 2);
  }
  int x = std::max(0, (screen_w - w) / 2);
  int y = std::max(1, (screen_h - h) / 3);

  const int list_h = std::max(0, h - 5);
  const int last_start = std::max(0, static_cast<int>(quick_pick_items.size()) - list_h);
  quick_pick_scroll = std::clamp(quick_pick_selected - list_h + 1, 0, last_start);

  QuickPickView view;
  view.title = quick_pick_title;
  view.query = quick_pick_query;
  view.selected = quick_pick_selected;
  view.all_count = (int)quick_pick_all_items.size();
  view.x = x;
  view.y = y;
  view.w = w;
  view.h = h;
  view.items.reserve(quick_pick_items.size());
  for (const auto &item : quick_pick_items)
  {
    QuickPickItemView v;
    v.label = item.label;
    v.detail = item.detail;
    v.preview = item.preview;
    v.severity = item.severity;
    v.fg = item.fg;
    view.items.push_back(std::move(v));
  }
  view.scroll = quick_pick_scroll;
  lua_api->emit_quick_pick(view);
}
