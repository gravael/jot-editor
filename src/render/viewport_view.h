#ifndef JOT_RENDER_VIEWPORT_VIEW_H
#define JOT_RENDER_VIEWPORT_VIEW_H

#include <cstdint>
#include <string>
#include <vector>

struct ViewportRowView
{
  int line = -1;
  int band_background = -1;
  int diagnostic_foreground = -1;
};

struct ViewportView
{
  int x = 0, y = 0, w = 0, h = 0;
  int content_width = 0, gutter_width = 0;
  int cursor_line = -1;
  bool relative_numbers = false;
  bool highlight_cursor_line = false;
  bool unsupported = false;
  bool placeholder = false;
  std::vector<ViewportRowView> rows;
};

struct ViewportSelectionView
{
  int x;
  int y;
  int width;
  int cursor_x;
  std::vector<int> point_carets;
};

struct ViewportTextRun
{
  int x;
  int y;
  std::string text;
  int fg;
  int bg;
  bool bold;
  bool italic;
  int underline;
  int underline_fg;
  std::uint32_t fg_rgb;
  std::uint32_t bg_rgb;
  bool dim;
  int cells;
};

#endif
