// Git panel renderer (src/git/git_panel_paint.cpp).
//
// Paints the lazygit-style git panel in the right dock: view tabs (Files /
// Branches / Commits / Stash), a branch header, status-colored rows with
// per-language Nerd Fonts file icons, section headers with counts and a
// focused border when the panel owns keyboard focus. Hands the model to the
// Lua side_panel handler when one is registered; the native fallback stays
// byte-identical.

#include "core/editor.h"
#include "core/file_icons.h"
#include "git/git_panel_models.h"
#include "lua/api/api.h"
#include "render/pane_edges.h"
#include "ui/text.h"

#include <algorithm>
#include <filesystem>

namespace
{
  namespace fs = std::filesystem;

  // Nerd Fonts glyphs (classic FontAwesome codepoints, present in every
  // Nerd Fonts build).
  constexpr const char *kIconConflict = "\uF071";  // warning triangle
  constexpr const char *kIconStaged = "\uF00C";    // check
  constexpr const char *kIconUnstaged = "\uF044";  // pencil
  constexpr const char *kIconUntracked = "\uF15B"; // file
  constexpr const char *kIconBranch = "\uE725";    // cod git-branch
  constexpr const char *kIconCommit = "\uE731";    // cod git-commit
  constexpr const char *kIconStash = "\uF187";     // archive

  // Status-pair letter -> theme color, matching the sidebar / diff panels.
  int status_fg(const Theme &theme, const std::string &xy)
  {
    if (jot_git_panel::status_section(xy) == "conflict")
    {
      return theme.fg_git_conflict;
    }
    const char primary =
        !xy.empty() && xy[0] != ' ' ? xy[0] : (!xy.empty() && xy.size() > 1 ? xy[1] : ' ');
    switch (primary)
    {
    case 'A':
      return theme.fg_git_added;
    case 'D':
      return theme.fg_git_deleted;
    case 'R':
      return theme.fg_git_renamed;
    case '?':
      return theme.fg_git_untracked;
    case 'M':
    default:
      return theme.fg_git_modified;
    }
  }

  struct SectionStyle
  {
    const char *glyph;
    int fg;
  };
  SectionStyle section_style(const Theme &theme, const std::string &section)
  {
    if (section == "conflict")
      return {kIconConflict, theme.fg_git_conflict};
    if (section == "staged")
      return {kIconStaged, theme.fg_git_added};
    if (section == "unstaged")
      return {kIconUnstaged, theme.fg_git_modified};
    return {kIconUntracked, theme.fg_git_untracked};
  }
} // namespace

void Editor::render_git_panel()
{
  if (!show_right_panel || active_right_panel_tab != RIGHT_PANEL_GIT || !ui)
  {
    return;
  }
  int panel_w = effective_right_panel_width();
  if (panel_w <= 0)
  {
    return;
  }

  const int panel_x = std::max(0, ui->get_render_width() - panel_w);
  const int panel_y = side_column_top();
  const int panel_h = std::max(1, ui->get_height() - status_height - panel_y);
  const int content_w = std::max(1, panel_w - 2);
  // No bottom border row to reserve: the panel's last row is content (the row
  // area the mouse handler already counts -- see pane_edges.h).
  const int content_h = std::max(1, panel_h - 3);

  SidePanelView view;
  view.mode = "git";
  view.x = panel_x;
  view.y = panel_y;
  view.w = panel_w;
  view.h = panel_h;
  view.title = " Git Panel ";
  build_right_panel_tab_strip_view(view);

  using namespace jot_git_panel;
  const jot_git_panel::State &state = git_panel;
  const bool files_view = state.view == View::Files;

  // View tabs (lazygit panel numbers: 2 files, 3 branches, 4 commits, 5 stash),
  // built from the same list the click hit-test walks. The active tab carries
  // the focused pair; an inactive tab under the pointer takes the focused
  // background with its own foreground, the vocabulary the dock's tab strip
  // already uses.
  int tab_x = panel_x + 1;
  const std::vector<ViewTab> tabs = view_tabs();
  for (int i = 0; i < (int)tabs.size(); i++)
  {
    const ViewTab &tab = tabs[(size_t)i];
    const int tab_w = (int)ui_cell_count(tab.label);
    if (tab_x + tab_w >= panel_x + panel_w - 1)
    {
      break;
    }
    const bool active = state.view == tab.view;
    view.tabs.push_back({tab.label, active});
    tab_x += tab_w;
  }

  // Header: repo name + current branch with drift + change counts.
  std::string repo = "<repo>";
  if (!git_root.empty())
  {
    std::error_code ec;
    repo = fs::path(git_root).filename().string();
    if (repo.empty())
    {
      repo = git_root;
    }
  }
  std::string branch_part = git_branch.empty() ? "(no branch)" : git_branch;
  if (git_ahead > 0 || git_behind > 0)
  {
    std::string drift;
    if (git_ahead > 0)
      drift += "\xe2\x86\x91" + std::to_string(git_ahead); // ↑
    if (git_behind > 0)
      drift += "\xe2\x86\x93" + std::to_string(git_behind); // ↓
    branch_part += " " + drift;
  }
  std::string counts;
  if (files_view)
  {
    if (git_conflict_count > 0)
      counts += " " + std::to_string(git_conflict_count) + " conflict"
                + (git_conflict_count > 1 ? "s" : "");
    if (git_staged_count > 0)
      counts += " " + std::to_string(git_staged_count) + " staged";
    if (git_unstaged_count > 0)
      counts += " " + std::to_string(git_unstaged_count) + " unstaged";
    if (git_untracked_count > 0)
      counts += " " + std::to_string(git_untracked_count) + " untracked";
  }
  else
  {
    counts += " (" + std::to_string(state.row_count()) + ")";
  }
  const std::string header = repo + " " + branch_part + counts;
  view.header = ui_truncate_cells(header, content_w);
  view.header_fg = theme.fg_status_info;
  // Flatten the current view into renderable rows and window them by scroll.
  const std::vector<FlatRow> flat = build_flat_rows(state);
  const int body_h = std::max(0, content_h - 1);

  if (flat.empty())
  {
    view.note = files_view ? "No changes, clean working tree" : "Nothing here, press r to refresh";
    view.note_fg = theme.fg_comment;
    lua_api->emit_side_panel(view);
    return;
  }

  const int max_scroll = std::max(0, (int)flat.size() - body_h);
  git_panel.scroll = std::clamp(git_panel.scroll, 0, max_scroll);

  for (int row = 0; row < body_h; row++)
  {
    const int flat_index = git_panel.scroll + row;
    if (flat_index >= (int)flat.size())
    {
      break;
    }
    const FlatRow &fr = flat[(size_t)flat_index];

    SidePanelRowView r;
    r.bg = theme.bg_terminal;
    if (fr.section)
    {
      const SectionStyle style = section_style(theme, fr.label);
      const int count = (int)std::count_if(state.files.begin(),
                                           state.files.end(),
                                           [&](const FileRow &f)
                                           { return status_section(f.status) == fr.label; });
      r.kind = "git_section";
      r.text = std::string(style.glyph) + " " + fr.label + " (" + std::to_string(count) + ")";
      r.fg = style.fg;
      r.bold = true;
    }
    else
    {
      r.text = fr.label;
      const bool selected = fr.index == state.selected;
      r.selected = selected;
      // Hover highlight (mouse motion); selection always wins the paint.
      r.hovered = !selected && fr.index == git_panel_hover_row;
      switch (state.view)
      {
      case View::Files:
      {
        const FileRow &file = state.files[(size_t)fr.index];
        r.kind = "git_file";
        r.fg = status_fg(theme, file.status);
        const jot_icons::FileTypeIcon fti = jot_icons::file_type_icon(file.rel_path);
        r.icon = fti.glyph;
        r.icon_fg = fti.color;
        break;
      }
      case View::Branches:
      {
        const BranchRow &branch = state.branches[(size_t)fr.index];
        r.kind = "git_branch";
        r.icon = kIconBranch;
        if (branch.current)
        {
          r.fg = theme.fg_status_file;
          r.bold = true;
          r.icon_fg = theme.fg_status_file;
        }
        else
        {
          r.fg = theme.fg_terminal;
          r.icon_fg = theme.fg_comment;
        }
        r.detail = branch.tracking;
        break;
      }
      case View::Commits:
      {
        const CommitRow &commit = state.commits[(size_t)fr.index];
        r.kind = "git_commit";
        r.icon = kIconCommit;
        r.icon_fg = theme.fg_comment;
        r.fg = theme.fg_terminal;
        r.lead_fg = theme.fg_status_info;
        r.lead_len = (int)commit.hash.size();
        break;
      }
      case View::Stash:
      {
        const StashRow &stash = state.stashes[(size_t)fr.index];
        r.kind = "git_stash";
        r.icon = kIconStash;
        r.icon_fg = theme.fg_comment;
        r.fg = theme.fg_terminal;
        r.lead_fg = theme.fg_status_warning;
        r.lead_len = (int)stash.ref.size();
        break;
      }
      }
      if (selected)
      {
        r.bold = true;
      }
    }
    view.rows.push_back(std::move(r));
  }

  // Pending two-step confirmation hint, or the current view's keys when the
  // list leaves a row for them. Both renderers draw these rows, so the Lua
  // handler shows the hints too instead of only the native fallback.
  if (!state.pending_confirm.empty())
  {
    SidePanelRowView hint;
    hint.text = " press d again to confirm ";
    hint.kind = "git_hint";
    hint.fg = theme.fg_status_warning;
    hint.bg = theme.bg_terminal;
    view.rows.push_back(std::move(hint));
  }
  else if ((int)view.rows.size() < body_h)
  {
    SidePanelRowView hint;
    hint.text = view_hint(state.view);
    hint.kind = "git_hint";
    hint.fg = theme.fg_comment;
    hint.bg = theme.bg_terminal;
    view.rows.push_back(std::move(hint));
  }

  lua_api->emit_side_panel(view);
}
