// Sidebar interaction: tree navigation, git view, tab / buffer actions,
// context keys, and mouse clicks.

#include "base/shell_util.h"
#include "base/string_util.h"
#include "cpp_assist.h"
#include "core/editor.h"
#include "folding.h"
#include "lua/api/api.h"
#include "ui/text.h"
#include "workspace/workspace_internal.h"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <filesystem>
#include <functional>
#include <sstream>
#include <system_error>
#include <unordered_set>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

using namespace workspace_internal;

namespace
{

  FileNode *find_node_by_path(std::vector<FileNode> &nodes, const std::string &path)
  {
    for (FileNode &node : nodes)
    {
      std::error_code ec;
      const std::string node_path = fs::absolute(fs::path(node.path), ec).lexically_normal().string();
      if (!ec && node_path == path)
      {
        return &node;
      }
      if (FileNode *child = find_node_by_path(node.children, path))
      {
        return child;
      }
    }
    return nullptr;
  }

  bool erase_pending_creation(std::vector<FileNode> &nodes)
  {
    auto pending = std::find_if(nodes.begin(), nodes.end(), [](const FileNode &node) {
      return node.is_pending_creation;
    });
    if (pending != nodes.end())
    {
      nodes.erase(pending);
      return true;
    }
    for (FileNode &node : nodes)
    {
      if (erase_pending_creation(node.children))
      {
        return true;
      }
    }
    return false;
  }

  bool valid_sidebar_name(const std::string &name)
  {
    if (name.empty() || name == "." || name == ".." || !ui_is_valid_utf8_sequence(name))
    {
      return false;
    }
    for (unsigned char byte : name)
    {
      if (byte < 0x20 || byte == 0x7f || byte == '/' || byte == '\\' || byte == ':'
          || byte == '<' || byte == '>' || byte == '|' || byte == '?' || byte == '*' || byte == '"')
      {
        return false;
      }
    }
    return name.back() != '.' && name.back() != ' ';
  }

  bool create_file_exclusive(const fs::path &path, std::string &error)
  {
#ifdef _WIN32
    const int fd = _wopen(path.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY,
                          _S_IREAD | _S_IWRITE);
#else
    int flags = O_CREAT | O_EXCL | O_WRONLY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = open(path.c_str(), flags, 0666);
#endif
    if (fd < 0)
    {
      error = errno == EEXIST ? "An entry with that name already exists"
                              : std::error_code(errno, std::generic_category()).message();
      return false;
    }
#ifdef _WIN32
    const int close_result = _close(fd);
#else
    const int close_result = close(fd);
#endif
    if (close_result == 0)
    {
      return true;
    }

    const int close_error = errno;
    std::error_code remove_error;
    fs::remove(path, remove_error);
    error = "Could not finish creating file: "
            + std::error_code(close_error, std::generic_category()).message();
    return false;
  }

  std::string utf8_from_codepoint(uint32_t codepoint)
  {
    std::string result;
    if (codepoint <= 0x7f)
    {
      result.push_back((char)codepoint);
    }
    else if (codepoint <= 0x7ff)
    {
      result.push_back((char)(0xc0 | (codepoint >> 6)));
      result.push_back((char)(0x80 | (codepoint & 0x3f)));
    }
    else if (codepoint <= 0xffff && (codepoint < 0xd800 || codepoint > 0xdfff))
    {
      result.push_back((char)(0xe0 | (codepoint >> 12)));
      result.push_back((char)(0x80 | ((codepoint >> 6) & 0x3f)));
      result.push_back((char)(0x80 | (codepoint & 0x3f)));
    }
    else if (codepoint <= 0x10ffff)
    {
      result.push_back((char)(0xf0 | (codepoint >> 18)));
      result.push_back((char)(0x80 | ((codepoint >> 12) & 0x3f)));
      result.push_back((char)(0x80 | ((codepoint >> 6) & 0x3f)));
      result.push_back((char)(0x80 | (codepoint & 0x3f)));
    }
    return result;
  }

  void collapse_all_nodes(std::vector<FileNode> &nodes)
  {
    for (auto &node : nodes)
    {
      if (node.is_dir)
      {
        node.expanded = false;
        if (!node.children.empty())
        {
          collapse_all_nodes(node.children);
        }
      }
    }
  }

  bool is_empty_scratch_buffer(const FileBuffer &buf)
  {
    return buf.filepath.empty() && !buf.modified && buf.line_count() == 1 && buf.line(0).empty();
  }
} // namespace
void Editor::handle_sidebar_input(int ch)
{
  // The rename field owns the keyboard while it is up: its letters are text,
  // not tree commands, and its Enter/Esc are the only way out.
  if (sidebar_renaming)
  {
    sidebar_handle_rename_key(ch);
    return;
  }

  if (ch == 'q' || ch == 'Q')
  {
    toggle_sidebar();
    return;
  }
  if (ch == ':')
  {
    open_command_palette(":");
    return;
  }

  static std::string pending_delete_path;
  static long long pending_delete_deadline_ms = 0;

  auto now_ms = []() -> long long
  {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
  };
  auto normalize_path = [](const std::string &path)
  {
    std::error_code ec;
    fs::path p = fs::absolute(path, ec);
    if (ec)
    {
      p = fs::path(path);
    }
    return p.lexically_normal().string();
  };
  auto starts_with_path = [](const std::string &child, const std::string &parent)
  {
    if (child.size() < parent.size())
    {
      return false;
    }
    if (child.compare(0, parent.size(), parent) != 0)
    {
      return false;
    }
    return child.size() == parent.size() || child[parent.size()] == '/'
           || child[parent.size()] == '\\';
  };
  auto close_buffers_for_path = [&](const std::string &target_abs, bool is_dir)
  {
    const std::string norm_target = normalize_path(target_abs);
    for (int i = (int)buffers.size() - 1; i >= 0; --i)
    {
      if (buffers[i].filepath.empty())
      {
        continue;
      }
      std::string buf_path = normalize_path(buffers[i].filepath);
      bool match = (!is_dir && buf_path == norm_target)
                   || (is_dir && starts_with_path(buf_path, norm_target));
      if (match)
      {
        close_buffer_at(i);
      }
    }
  };
  auto to_workspace_relative = [&](const std::string &abs_path)
  {
    fs::path rel = fs::path(abs_path).lexically_relative(fs::path(root_dir));
    std::string rel_s = rel.string();
    if (!rel_s.empty() && rel_s != "." && rel_s.find("..") != 0)
    {
      return rel_s;
    }
    return abs_path;
  };
  if (ch == '\t')
  {
    if (explorer_only())
    {
      return;
    }
    active_sidebar_view =
        active_sidebar_view == SIDEBAR_VIEW_EXPLORER ? SIDEBAR_VIEW_GIT : SIDEBAR_VIEW_EXPLORER;
    if (active_sidebar_view == SIDEBAR_VIEW_GIT)
    {
      refresh_git_status(true);
    }
    needs_redraw = true;
    return;
  }

  if (!explorer_only() && active_sidebar_view == SIDEBAR_VIEW_GIT)
  {
    std::vector<GitSidebarRow> git_rows = build_git_sidebar_rows();
    const int view_h = std::max(1, sidebar_list_rows());
    auto clamp_scroll = [&]()
    {
      int max_scroll = std::max(0, (int)git_rows.size() - view_h);
      git_sidebar_scroll = std::clamp(git_sidebar_scroll, 0, max_scroll);
    };
    auto ensure_selected_visible = [&]()
    {
      if (git_sidebar_selected < git_sidebar_scroll)
      {
        git_sidebar_scroll = git_sidebar_selected;
      }
      else if (git_sidebar_selected >= git_sidebar_scroll + view_h)
      {
        git_sidebar_scroll = git_sidebar_selected - view_h + 1;
      }
      clamp_scroll();
    };

    if (!git_rows.empty())
    {
      git_sidebar_selected = std::clamp(git_sidebar_selected, 0, (int)git_rows.size() - 1);
    }
    else
    {
      git_sidebar_selected = 0;
    }
    clamp_scroll();

    auto selected_path = [&]() -> std::string
    {
      if (git_rows.empty() || git_sidebar_selected < 0
          || git_sidebar_selected >= (int)git_rows.size())
      {
        return "";
      }
      return git_rows[(size_t)git_sidebar_selected].path;
    };
    auto selected_rel = [&]() -> std::string
    {
      if (git_rows.empty() || git_sidebar_selected < 0
          || git_sidebar_selected >= (int)git_rows.size())
      {
        return "";
      }
      return git_rows[(size_t)git_sidebar_selected].relative_path;
    };

    if (ch == 1008 || ch == 'k')
    {
      if (git_sidebar_selected > 0)
      {
        git_sidebar_selected--;
        ensure_selected_visible();
        needs_redraw = true;
      }
      return;
    }
    if (ch == 1009 || ch == 'j')
    {
      if (git_sidebar_selected < (int)git_rows.size() - 1)
      {
        git_sidebar_selected++;
        ensure_selected_visible();
        needs_redraw = true;
      }
      return;
    }
    if (ch == 1015)
    {
      git_sidebar_selected = std::max(0, git_sidebar_selected - view_h);
      ensure_selected_visible();
      needs_redraw = true;
      return;
    }
    if (ch == 1016)
    {
      git_sidebar_selected =
          std::min(std::max(0, (int)git_rows.size() - 1), git_sidebar_selected + view_h);
      ensure_selected_visible();
      needs_redraw = true;
      return;
    }
    if (ch == 1012)
    {
      git_sidebar_selected = 0;
      ensure_selected_visible();
      needs_redraw = true;
      return;
    }
    if (ch == 1013)
    {
      git_sidebar_selected = std::max(0, (int)git_rows.size() - 1);
      ensure_selected_visible();
      needs_redraw = true;
      return;
    }
    if (ch == '\n' || ch == 13 || ch == 'l' || ch == 1010)
    {
      std::string path = selected_path();
      if (!path.empty())
      {
        open_file(path, false);
        focus_state = FOCUS_EDITOR;
        needs_redraw = true;
      }
      return;
    }
    if (ch == 'r' || ch == 'R')
    {
      refresh_git_status(true);
      message = has_git_repo() ? "Git: refreshed" : "Git: not a repository";
      needs_redraw = true;
      return;
    }
    if (ch == 'a')
    {
      refresh_git_status(true);
      if (!has_git_repo())
      {
        message = "Git: not a repository";
      }
      else if (git_stage_all())
      {
        message = "Git staged all changes";
      }
      else
      {
        message = "Git stage all failed";
      }
      needs_redraw = true;
      return;
    }
    if (ch == 's')
    {
      std::string path = selected_path();
      refresh_git_status(true);
      if (path.empty() || !has_git_repo())
      {
        message = "Git: select a changed file";
      }
      else if (git_stage_path(path))
      {
        message = "Git staged: " + selected_rel();
      }
      else
      {
        message = "Git stage failed";
      }
      needs_redraw = true;
      return;
    }
    if (ch == 'u')
    {
      std::string path = selected_path();
      refresh_git_status(true);
      if (path.empty() || !has_git_repo())
      {
        message = "Git: select a changed file";
      }
      else if (git_unstage_path(path))
      {
        message = "Git unstaged: " + selected_rel();
      }
      else
      {
        message = "Git unstage failed";
      }
      needs_redraw = true;
      return;
    }
    if (ch == 'd' || ch == 'D')
    {
      std::string path = selected_path();
      refresh_git_status(true);
      if (path.empty() || !has_git_repo())
      {
        message = "Git: select a changed file";
      }
      else
      {
        std::string rel = to_git_relative_path(path);
        std::string diff = run_git_capture(std::string(ch == 'D' ? "diff --staged -- " : "diff -- ")
                                           + shell_util::shell_quote(rel));
        if (diff.empty())
        {
          message = ch == 'D' ? "Git diff: no staged changes for " + rel
                              : "Git diff: no unstaged changes for " + rel;
        }
        else
        {
          show_popup(string_util::limit_lines(diff, 18), "Git Diff");
        }
      }
      needs_redraw = true;
      return;
    }
    return;
  }

  std::vector<FileNode *> flat;
  flatten_nodes_mut(file_tree, flat);

  int view_h = std::max(1, sidebar_list_rows());
  auto clamp_scroll = [&]()
  {
    int max_scroll = std::max(0, (int)flat.size() - view_h);
    file_tree_scroll = std::clamp(file_tree_scroll, 0, max_scroll);
  };
  auto ensure_selected_visible = [&]()
  {
    if (file_tree_selected < file_tree_scroll)
    {
      file_tree_scroll = file_tree_selected;
    }
    else if (file_tree_selected >= file_tree_scroll + view_h)
    {
      file_tree_scroll = file_tree_selected - view_h + 1;
    }
    clamp_scroll();
  };

  file_tree_selected = std::clamp(file_tree_selected, -1, std::max(-1, (int)flat.size() - 1));
  clamp_scroll();

  // Cursor keys walk the column's rows. Its ends stop the cursor (no wrap).
  if (ch == 1008 || ch == 'k' || ch == 1009 || ch == 'j')
  {
    sidebar_move_cursor((ch == 1008 || ch == 'k') ? -1 : 1);
    return;
  }

  // Page / Home / End stay inside the list.
  if (ch == 1012 || ch == 1013 || ch == 1015 || ch == 1016)
  {
    const int count = sidebar_section_row_count();
    if (count <= 0)
    {
      return;
    }
    int index = std::clamp(sidebar_section_cursor(), 0, count - 1);
    const int page = std::max(1, sidebar_sections_layout().explorer.h);
    if (ch == 1012)
    {
      index = 0;
    }
    else if (ch == 1013)
    {
      index = count - 1;
    }
    else if (ch == 1015)
    {
      index = std::max(0, index - page);
    }
    else
    {
      index = std::min(count - 1, index + page);
    }
    sidebar_set_cursor(index);
    needs_redraw = true;
    return;
  }

  if (ch == '*' || ch == 'Z')
  {
    // A symlinked directory is followed once per level and the tree keeps no
    // record of where it has already been, so a link that leads back to an
    // ancestor (build trees make these: `_deps/<name>-src`) expands into an
    // endless chain of rows and an unbounded amount of work. The depth cap is
    // the same guard for a real tree deep enough to matter.
    constexpr int kMaxExpandDepth = 16;
    std::function<void(std::vector<FileNode> &)> expand_all = [&](std::vector<FileNode> &nodes)
    {
      for (auto &node : nodes)
      {
        if (!node.is_dir || node.depth >= kMaxExpandDepth)
        {
          continue;
        }
        std::error_code link_ec;
        if (fs::is_symlink(fs::path(node.path), link_ec) || link_ec)
        {
          continue;
        }
        node.expanded = true;
        refresh_tree_children(node);
        expand_all(node.children);
      }
    };
    expand_all(file_tree);
    invalidate_sidebar_tree_cache();
    message = "Explorer: expanded all";
    needs_redraw = true;
    return;
  }

  if (ch == 'z')
  {
    collapse_all_nodes(file_tree);
    invalidate_sidebar_tree_cache();
    file_tree_selected = 0;
    file_tree_scroll = 0;
    message = "Explorer: collapsed all";
    needs_redraw = true;
    return;
  }

  if (ch == 'E')
  {
    // Reveal the active buffer's file: expand every directory along the
    // path from the workspace root, then select and scroll to the row.
    if (current_buffer < 0 || current_buffer >= (int)buffers.size())
    {
      return;
    }
    const std::string target = normalize_path(buffers[current_buffer].filepath);
    if (target.empty())
    {
      return;
    }
    std::error_code ec;
    fs::path rel = fs::path(target).lexically_relative(fs::path(root_dir));
    const std::string rel_s = rel.string();
    if (rel.empty() || rel_s == "." || rel_s == ".." || rel_s.rfind("../", 0) == 0
        || rel_s.rfind("..\\", 0) == 0)
    {
      message = "Not under the workspace root";
      needs_redraw = true;
      return;
    }

    std::vector<FileNode> *level = &file_tree;
    fs::path walk = fs::path(root_dir);
    for (const auto &part : rel)
    {
      const std::string comp = part.string();
      walk /= comp;
      auto it = std::find_if(
          level->begin(), level->end(), [&](const FileNode &n) { return n.name == comp; });
      if (it == level->end())
      {
        message = "Not in the tree (hidden?): " + comp;
        needs_redraw = true;
        return;
      }
      if (!it->is_dir)
      {
        // Found the file: select and reveal it.
        invalidate_sidebar_tree_cache();
        std::vector<FileNode *> refreshed;
        flatten_nodes_mut(file_tree, refreshed);
        for (int i = 0; i < (int)refreshed.size(); i++)
        {
          if (normalize_path(refreshed[i]->path) == target)
          {
            file_tree_selected = i;
            break;
          }
        }
        flat = refreshed;
        clamp_scroll();
        if (file_tree_selected < file_tree_scroll)
        {
          file_tree_scroll = file_tree_selected;
        }
        else if (file_tree_selected >= file_tree_scroll + view_h)
        {
          file_tree_scroll = std::max(0, file_tree_selected - view_h + 1);
          clamp_scroll();
        }
        message = "Revealed: " + to_workspace_relative(target);
        needs_redraw = true;
        return;
      }
      if (!it->expanded)
      {
        it->expanded = true;
        refresh_tree_children(*it);
      }
      level = &it->children;
    }
    return;
  }

  if (ch == '\n' || ch == 13)
  {
    sidebar_activate_cursor();
    return;
  }

  if (ch == 'l' || ch == 1010)
  {
    flatten_nodes_mut(file_tree, flat);
    if (file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
    {
      FileNode *node = flat[file_tree_selected];
      if (node->is_dir && !node->expanded)
      {
        node->expanded = true;
        refresh_tree_children(*node);
        invalidate_sidebar_tree_cache();
        needs_redraw = true;
      }
      else if (!node->is_dir)
      {
        if (node->is_zip_entry)
        {
          open_zip_entry(node->zip_archive_path, node->zip_entry_path);
        }
        else if (node->is_zip_archive)
        {
          open_zip_archive(node->path);
        }
        else
        {
          load_file(node->path);
        }
        focus_state = FOCUS_EDITOR;
        record_jump();
        needs_redraw = true;
      }
    }
    return;
  }

  if (ch == 'h' || ch == 1011)
  {
    if (file_tree_selected == -1)
    {
      // The root row is the explorer's own folder: Left closes the section.
      sidebar_toggle_explorer();
      return;
    }
    flatten_nodes_mut(file_tree, flat);
    if (file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
    {
      FileNode *node = flat[file_tree_selected];
      if (node->is_dir && node->expanded)
      {
        node->expanded = false;
        invalidate_sidebar_tree_cache();
        needs_redraw = true;
      }
      else if (node->depth == 0)
      {
        file_tree_selected = -1;
        file_tree_scroll = 0;
        needs_redraw = true;
      }
      else if (node->depth > 0)
      {
        int target_depth = node->depth - 1;
        for (int i = file_tree_selected - 1; i >= 0; i--)
        {
          if (flat[i]->depth == target_depth)
          {
            file_tree_selected = i;
            ensure_selected_visible();
            needs_redraw = true;
            break;
          }
        }
      }
    }
    return;
  }

  if (ch == 'r' || ch == 'R')
  {
    if (ch == 'r')
    {
      sidebar_begin_rename();
      return;
    }

    std::string selected_path;
    if (!flat.empty() && file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
    {
      selected_path = flat[file_tree_selected]->path;
    }

    load_file_tree(root_dir);

    if (!selected_path.empty())
    {
      std::vector<FileNode *> refreshed;
      flatten_nodes_mut(file_tree, refreshed);
      for (int i = 0; i < (int)refreshed.size(); i++)
      {
        if (refreshed[i]->path == selected_path)
        {
          file_tree_selected = i;
          break;
        }
      }
      int max_scroll = std::max(0, (int)refreshed.size() - view_h);
      file_tree_scroll = std::clamp(file_tree_selected - view_h / 2, 0, max_scroll);
    }

    message = "Explorer: refreshed";
    needs_redraw = true;
    return;
  }

  if (ch == 'a')
  {
    std::string target_path = root_dir;
    bool target_is_dir = true;
    if (!flat.empty() && file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
    {
      FileNode *node = flat[file_tree_selected];
      if (node->is_zip_archive || node->is_zip_entry)
      {
        set_message("Extract ZIP entries before creating files inside them", true);
        return;
      }
      target_path = node->path;
      target_is_dir = node->is_dir;
    }
    sidebar_begin_create(false, target_path, target_is_dir);
    return;
  }

  if (ch == 'A')
  {
    std::string target_path = root_dir;
    bool target_is_dir = true;
    if (!flat.empty() && file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
    {
      FileNode *node = flat[file_tree_selected];
      if (node->is_zip_archive || node->is_zip_entry)
      {
        set_message("Extract ZIP entries before creating folders inside them", true);
        return;
      }
      target_path = node->path;
      target_is_dir = node->is_dir;
    }
    sidebar_begin_create(true, target_path, target_is_dir);
    return;
  }

  if (ch == 'i')
  {
    if (flat.empty() || file_tree_selected < 0 || file_tree_selected >= (int)flat.size())
    {
      return;
    }
    FileNode *node = flat[file_tree_selected];
    if (node->is_zip_archive || node->is_zip_entry)
    {
      set_message("Extract ZIP entries before generating C++ files", true);
      return;
    }
    if (node->is_dir)
    {
      message = "Select a C++ header or source file";
      needs_redraw = true;
      return;
    }
    fs::path selected(node->path);
    if (!CppAssist::is_header_path(selected) && !CppAssist::is_source_path(selected))
    {
      message = "Select a C++ header or source file";
      needs_redraw = true;
      return;
    }
    execute_command("cppimpl " + to_workspace_relative(node->path));
    return;
  }

  if (ch == 'C')
  {
    std::string target = root_dir;
    if (!flat.empty() && file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
    {
      FileNode *node = flat[file_tree_selected];
      if (node->is_zip_archive || node->is_zip_entry)
      {
        set_message("Extract ZIP entries before generating C++ files", true);
        return;
      }
      if (node->is_dir)
      {
        target = node->path;
      }
      else
      {
        fs::path selected(node->path);
        if (CppAssist::is_header_path(selected) || CppAssist::is_source_path(selected))
        {
          target = selected.replace_extension("").string();
        }
        else
        {
          target = selected.parent_path().string();
        }
      }
    }
    std::string rel = to_workspace_relative(target);
    if (!rel.empty() && rel != "." && rel.back() != '/' && rel.back() != '\\'
        && (target == root_dir || fs::is_directory(target)))
    {
      rel += "/";
    }
    else if (rel == ".")
    {
      rel.clear();
    }
    show_command_palette = true;
    command_palette_query = "cpppair " + rel;
    command_palette_results.clear();
    command_palette_selected = 0;
    command_palette_theme_mode = false;
    command_palette_theme_original.clear();
    refresh_command_palette();
    needs_redraw = true;
    return;
  }

  if (ch == 'd')
  {
    if (flat.empty() || file_tree_selected < 0 || file_tree_selected >= (int)flat.size())
    {
      return;
    }
    FileNode *node = flat[file_tree_selected];
    const std::string node_path = normalize_path(node->path);
    const std::string node_name = node->name;
    const long long now = now_ms();

    if (pending_delete_path == node_path && now <= pending_delete_deadline_ms)
    {
      std::error_code ec;
      bool is_dir = fs::is_directory(node_path, ec);
      close_buffers_for_path(node_path, is_dir);
      if (is_dir)
      {
        fs::remove_all(node_path, ec);
      }
      else
      {
        fs::remove(node_path, ec);
      }
      pending_delete_path.clear();
      pending_delete_deadline_ms = 0;
      if (ec)
      {
        message = "Delete failed: " + ec.message();
      }
      else
      {
        load_file_tree(root_dir);
        file_tree_selected = 0;
        file_tree_scroll = 0;
        message = "Deleted: " + node_name;
      }
      needs_redraw = true;
      return;
    }

    pending_delete_path = node_path;
    pending_delete_deadline_ms = now + 1400;
    message = "Press d again to delete: " + node->name;
    needs_redraw = true;
    return;
  }

  if (ch == 'g' || ch == 'G')
  {
    refresh_git_status(true);
    if (has_git_repo())
    {
      message = "Git: " + git_branch + " (+" + std::to_string(git_staged_count) + " ~"
                + std::to_string(git_unstaged_count) + " ?" + std::to_string(git_untracked_count)
                + ")";
    }
    else
    {
      message = "Git: not a repository";
    }
    needs_redraw = true;
    return;
  }

  if (ch == '.')
  {
    std::string selected_path;
    if (!flat.empty() && file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
    {
      selected_path = flat[file_tree_selected]->path;
    }

    sidebar_show_hidden = !sidebar_show_hidden;
    load_file_tree(root_dir);

    if (!selected_path.empty())
    {
      std::vector<FileNode *> refreshed;
      flatten_nodes_mut(file_tree, refreshed);
      for (int i = 0; i < (int)refreshed.size(); i++)
      {
        if (refreshed[i]->path == selected_path)
        {
          file_tree_selected = i;
          break;
        }
      }
    }

    message =
        sidebar_show_hidden ? "Explorer: showing hidden files" : "Explorer: hiding hidden files";
    needs_redraw = true;
    return;
  }

  if (ch == 127 || ch == 8)
  {
    fs::path current(root_dir);
    if (current.has_parent_path())
    {
      fs::path parent = current.parent_path();
      if (!parent.empty() && parent != current)
      {
        open_workspace(parent.string(), true);
      }
    }
    return;
  }
}
Editor::SidebarHit Editor::sidebar_hit_test(int y) const
{
  SidebarHit hit;
  const jot_sidebar::Layout sections = sidebar_sections_layout();
  const int index = jot_sidebar::index_in_section(sections.explorer, y);
  if (index == -2)
  {
    return hit;
  }
  hit.index = index;
  return hit;
}

int Editor::sidebar_data_index(const SidebarHit &hit) const
{
  return hit.index - 1 + file_tree_scroll; // row 0 is the pinned root
}

int Editor::sidebar_content_x() const
{
  const int w = effective_sidebar_width();
  const int rail_w =
      explorer_only() ? 0 : std::min(sidebar_activity_rail_width(), std::max(1, w - 1));
  return std::max(1, rail_w);
}

void Editor::sidebar_update_hover(int x, int y)
{
  int index = -2;
  if (show_sidebar && !sidebar_hidden_for_width_ && x >= 0 && x < effective_sidebar_width())
  {
    const ContentColumn col = side_column();
    // The activity rail is not a row: it switches views, so it never takes a
    // row highlight (the click path reads it the same way).
    const bool on_rail = !explorer_only() && x < sidebar_activity_rail_width();
    if (!on_rail && y >= col.top && y < col.bottom)
    {
      index = sidebar_hit_test(y).index;
    }
  }
  if (sidebar_hover_index == index)
  {
    return;
  }
  sidebar_hover_index = index;
  needs_redraw = true;
}

int Editor::sidebar_section_row_count() const
{
  // The pinned root row is always there, collapsed or not: it is what reopens
  // a folded tree, now that no header row sits above it.
  return 1 + (int)sidebar_render_cache_.rows.size();
}

int Editor::sidebar_section_cursor() const
{
  return file_tree_selected + 1; // display space: 0 is the pinned root row
}

void Editor::sidebar_set_cursor(int index)
{
  file_tree_selected = index - 1;
  sidebar_reveal_cursor();
}

void Editor::sidebar_reveal_cursor()
{
  // The list shows sidebar_list_rows() rows starting at file_tree_scroll. The
  // pinned root row above it is not one of them, so the cursor sitting there
  // (-1) needs no scroll. Without this the cursor walked past the last visible
  // row and kept going: the selection moved, the window stayed put.
  if (file_tree_selected < 0)
  {
    return;
  }
  const int view_h = std::max(1, sidebar_list_rows());
  const int rows = std::max(0, sidebar_section_row_count() - 1);
  if (file_tree_selected < file_tree_scroll)
  {
    file_tree_scroll = file_tree_selected;
  }
  else if (file_tree_selected >= file_tree_scroll + view_h)
  {
    file_tree_scroll = file_tree_selected - view_h + 1;
  }
  file_tree_scroll = std::clamp(file_tree_scroll, 0, std::max(0, rows - view_h));
}

void Editor::sidebar_move_cursor(int delta)
{
  if (delta == 0 || !show_sidebar)
  {
    return;
  }
  // One list: the cursor walks its rows and stops at either end (no wrap, and
  // no neighbouring section to step into).
  const int count = sidebar_section_row_count();
  if (count <= 0)
  {
    return;
  }
  sidebar_set_cursor(std::clamp(sidebar_section_cursor() + delta, 0, count - 1));
  focus_state = FOCUS_SIDEBAR;
  needs_redraw = true;
}

void Editor::sidebar_toggle_explorer()
{
  sidebar_explorer_open = !sidebar_explorer_open;
  needs_redraw = true;
}

void Editor::sidebar_activate_cursor()
{
  // The pinned root row toggles the whole section, a directory opens or closes,
  // and a file opens in the editor.
  if (file_tree_selected == -1)
  {
    sidebar_toggle_explorer();
    return;
  }

  std::vector<FileNode *> flat;
  flatten_nodes_mut(file_tree, flat);
  if (file_tree_selected >= 0 && file_tree_selected < (int)flat.size())
  {
    FileNode *node = flat[(size_t)file_tree_selected];
    if (node->is_dir)
    {
      node->expanded = !node->expanded;
      if (node->expanded)
      {
        refresh_tree_children(*node);
      }
      invalidate_sidebar_tree_cache();
    }
    else if (node->is_zip_entry)
    {
      open_zip_entry(node->zip_archive_path, node->zip_entry_path);
      focus_state = FOCUS_EDITOR;
      record_jump();
    }
    else
    {
      load_file(node->path);
      focus_state = FOCUS_EDITOR;
      record_jump();
    }
  }
  needs_redraw = true;
}

void Editor::sidebar_begin_rename()
{
  // The pinned root row is the workspace itself: it has no name to edit.
  if (file_tree_selected < 0)
  {
    return;
  }
  std::vector<FileNode *> flat;
  flatten_nodes_mut(file_tree, flat);
  if (file_tree_selected >= (int)flat.size())
  {
    return;
  }
  const FileNode *node = flat[(size_t)file_tree_selected];
  if (node->is_zip_archive || node->is_zip_entry)
  {
    set_message("ZIP entries are read-only; extract them before renaming", true);
    return;
  }
  sidebar_reset_inline_edit();
  sidebar_renaming = true;
  sidebar_inline_edit_mode = SidebarInlineEditMode::Rename;
  sidebar_rename_path = node->path;
  sidebar_rename_input = node->name;
  sidebar_rename_cursor = (int)sidebar_rename_input.size();
  sidebar_rename_select_all = false;
  focus_state = FOCUS_SIDEBAR;
  needs_redraw = true;
}

void Editor::sidebar_begin_create(bool folder,
                                  const std::string &target_path,
                                  bool target_is_dir)
{
  if (sidebar_renaming || root_dir.empty())
  {
    return;
  }

  std::error_code ec;
  const fs::path workspace_root = fs::absolute(root_dir, ec).lexically_normal();
  if (ec)
  {
    set_message("Cannot find the workspace folder", true);
    return;
  }
  const fs::path target = target_path.empty()
                              ? workspace_root
                              : fs::absolute(fs::path(target_path), ec).lexically_normal();
  if (ec)
  {
    set_message("Cannot find the selected folder", true);
    return;
  }
  const fs::path parent_path = (target_is_dir ? target : target.parent_path()).lexically_normal();
  if (!fs::is_directory(parent_path, ec) || ec)
  {
    set_message("Cannot create an entry in that folder", true);
    return;
  }

  const bool previous_selection_was_root = file_tree_selected < 0;
  std::string previous_selection_path;
  std::vector<FileNode *> flat;
  flatten_nodes_mut(file_tree, flat);
  if (!previous_selection_was_root && file_tree_selected < (int)flat.size())
  {
    previous_selection_path = flat[(size_t)file_tree_selected]->path;
  }

  FileNode *parent_node = nullptr;
  const std::string parent_name = parent_path.string();
  if (parent_path != workspace_root)
  {
    parent_node = find_node_by_path(file_tree, parent_name);
    if (!parent_node || !parent_node->is_dir || parent_node->is_zip_archive
        || parent_node->is_zip_entry)
    {
      set_message("Choose a folder in the workspace first", true);
      return;
    }
    parent_node->expanded = true;
    refresh_tree_children(*parent_node);
    parent_node = find_node_by_path(file_tree, parent_name);
    if (!parent_node)
    {
      set_message("Cannot refresh the selected folder", true);
      return;
    }
  }

  sidebar_reset_inline_edit();
  sidebar_inline_edit_mode = folder ? SidebarInlineEditMode::NewFolder
                                    : SidebarInlineEditMode::NewFile;
  sidebar_creation_parent_path = parent_name;
  sidebar_previous_selection_was_root = previous_selection_was_root;
  sidebar_previous_selection_path = std::move(previous_selection_path);

  FileNode pending{};
  pending.is_dir = false;
  pending.is_pending_creation = true;
  pending.depth = parent_node ? parent_node->depth + 1 : 0;
  std::vector<FileNode> &siblings = parent_node ? parent_node->children : file_tree;
  siblings.push_back(std::move(pending));
  invalidate_sidebar_tree_cache();

  sidebar_renaming = true;
  sidebar_rename_input.clear();
  sidebar_rename_cursor = 0;
  sidebar_rename_select_all = false;
  flat.clear();
  flatten_nodes_mut(file_tree, flat);
  for (int i = 0; i < (int)flat.size(); ++i)
  {
    if (flat[(size_t)i]->is_pending_creation)
    {
      file_tree_selected = i;
      break;
    }
  }
  focus_state = FOCUS_SIDEBAR;
  sidebar_reveal_cursor();
  needs_redraw = true;
}

void Editor::sidebar_remove_pending_creation()
{
  if (erase_pending_creation(file_tree))
  {
    invalidate_sidebar_tree_cache();
  }
}

void Editor::sidebar_reset_inline_edit()
{
  sidebar_renaming = false;
  sidebar_inline_edit_mode = SidebarInlineEditMode::Rename;
  sidebar_rename_path.clear();
  sidebar_creation_parent_path.clear();
  sidebar_previous_selection_path.clear();
  sidebar_previous_selection_was_root = false;
  sidebar_rename_input.clear();
  sidebar_rename_cursor = 0;
  sidebar_rename_visible_cells = 0;
  sidebar_rename_visible_start = 0;
  sidebar_rename_select_all = false;
}

void Editor::sidebar_cancel_rename()
{
  const bool creating = sidebar_inline_edit_mode != SidebarInlineEditMode::Rename;
  const std::string previous_path = sidebar_previous_selection_path;
  const bool previous_root = sidebar_previous_selection_was_root;
  if (creating)
  {
    sidebar_remove_pending_creation();
  }
  sidebar_reset_inline_edit();
  if (creating)
  {
    file_tree_selected = previous_root ? -1 : 0;
    if (!previous_root)
    {
      std::vector<FileNode *> flat;
      flatten_nodes_mut(file_tree, flat);
      for (int i = 0; i < (int)flat.size(); ++i)
      {
        std::error_code ec;
        const std::string row_path = fs::absolute(fs::path(flat[(size_t)i]->path), ec)
                                         .lexically_normal()
                                         .string();
        const std::string wanted = fs::absolute(fs::path(previous_path), ec)
                                       .lexically_normal()
                                       .string();
        if (!ec && row_path == wanted)
        {
          file_tree_selected = i;
          break;
        }
      }
    }
    sidebar_reveal_cursor();
  }
  needs_redraw = true;
}

void Editor::sidebar_commit_rename()
{
  if (!sidebar_renaming)
  {
    return;
  }
  const std::string from = sidebar_rename_path;
  const std::string name = sidebar_rename_input;
  const SidebarInlineEditMode mode = sidebar_inline_edit_mode;
  const bool creating = mode != SidebarInlineEditMode::Rename;
  const std::string old_name = fs::path(from).filename().string();
  if (name.empty())
  {
    if (creating)
    {
      set_message(mode == SidebarInlineEditMode::NewFolder ? "Folder name cannot be empty"
                                                           : "File name cannot be empty",
                  true);
    }
    else
    {
      sidebar_cancel_rename();
      set_message("Rename cancelled (empty name)");
    }
    return;
  }
  if (!creating && name == old_name)
  {
    sidebar_cancel_rename();
    return;
  }
  // A tree row names one entry: a separator would move it instead of renaming
  // it, which is :rename's job, not this field's.
  if (!valid_sidebar_name(name))
  {
    set_message("Use a valid name without path separators or control characters", true);
    needs_redraw = true;
    return;
  }

  const fs::path parent = creating ? fs::path(sidebar_creation_parent_path)
                                   : fs::path(from).parent_path();
  const std::string to = (parent / fs::path(name)).lexically_normal().string();
  if (creating)
  {
    std::string error;
    if (mode == SidebarInlineEditMode::NewFolder)
    {
      std::error_code ec;
      if (!fs::create_directory(to, ec))
      {
        error = ec ? "Could not create folder: " + ec.message()
                   : "An entry with that name already exists";
      }
    }
    else if (!create_file_exclusive(fs::path(to), error))
    {
      error = "Could not create file: " + error;
    }
    if (!error.empty())
    {
      set_message(error, true);
      needs_redraw = true;
      return;
    }

    sidebar_remove_pending_creation();
    sidebar_reset_inline_edit();
    load_file_tree(root_dir);
    std::vector<FileNode *> flat;
    flatten_nodes_mut(file_tree, flat);
    std::error_code wanted_ec;
    const std::string wanted = fs::absolute(fs::path(to), wanted_ec).lexically_normal().string();
    for (int i = 0; i < (int)flat.size(); ++i)
    {
      std::error_code row_ec;
      const std::string row_path =
          fs::absolute(fs::path(flat[(size_t)i]->path), row_ec).lexically_normal().string();
      if (!wanted_ec && !row_ec && row_path == wanted)
      {
        file_tree_selected = i;
        break;
      }
    }
    sidebar_reveal_cursor();
    if (mode == SidebarInlineEditMode::NewFile)
    {
      open_file(to, false);
      focus_state = FOCUS_EDITOR;
      set_message("Created file: " + name);
    }
    else
    {
      focus_state = FOCUS_SIDEBAR;
      set_message("Created folder: " + name);
    }
    needs_redraw = true;
    return;
  }

  const std::string error = rename_path_on_disk(from, to);
  if (!error.empty())
  {
    set_message(error);
    needs_redraw = true;
    return;
  }

  sidebar_reset_inline_edit();

  // The tree reloaded from disk with the old path gone, so the cursor is put
  // back on the renamed row by its new path.
  std::string wanted = to;
  std::error_code ec;
  wanted = fs::absolute(fs::path(to), ec).lexically_normal().string();
  std::vector<FileNode *> flat;
  flatten_nodes_mut(file_tree, flat);
  for (int i = 0; i < (int)flat.size(); i++)
  {
    std::error_code row_ec;
    const std::string row_path = fs::absolute(fs::path(flat[(size_t)i]->path), row_ec)
                                     .lexically_normal()
                                     .string();
    if (row_path == wanted)
    {
      file_tree_selected = i;
      break;
    }
  }
  sidebar_reveal_cursor();
  set_message("Renamed to: " + name);
  needs_redraw = true;
}

void Editor::sidebar_handle_rename_key(int ch)
{
  std::string &input = sidebar_rename_input;
  if (ch == 27)
  {
    const bool creating = sidebar_inline_edit_mode != SidebarInlineEditMode::Rename;
    sidebar_cancel_rename();
    set_message(creating ? "Entry creation cancelled" : "Rename cancelled");
    return;
  }
  if (ch == '\n' || ch == 13)
  {
    sidebar_commit_rename();
    return;
  }
  if (ch == 127 || ch == 8)
  {
    if (sidebar_rename_select_all)
    {
      input.clear();
      sidebar_rename_cursor = 0;
      sidebar_rename_select_all = false;
      needs_redraw = true;
    }
    else if (sidebar_rename_cursor > 0)
    {
      const int previous = ui_prev_grapheme_boundary(input, sidebar_rename_cursor);
      input.erase((size_t)previous, (size_t)(sidebar_rename_cursor - previous));
      sidebar_rename_cursor = previous;
      needs_redraw = true;
    }
    return;
  }
  // Left/right walk the field; the tree's own cursor keys never see the key
  // while the field is up. Any move drops the select-all highlight.
  if (ch == 1008 || ch == 1011)
  {
    sidebar_rename_cursor = ui_prev_grapheme_boundary(input, sidebar_rename_cursor);
    sidebar_rename_select_all = false;
    needs_redraw = true;
    return;
  }
  if (ch == 1009 || ch == 1010)
  {
    sidebar_rename_cursor = ui_next_grapheme_boundary(input, sidebar_rename_cursor);
    sidebar_rename_select_all = false;
    needs_redraw = true;
    return;
  }
  if (ch == 1012)
  {
    sidebar_rename_cursor = 0;
    sidebar_rename_select_all = false;
    needs_redraw = true;
    return;
  }
  if (ch == 1013)
  {
    sidebar_rename_cursor = (int)input.size();
    sidebar_rename_select_all = false;
    needs_redraw = true;
    return;
  }
  const bool reserved_key = (ch >= 1000 && ch <= 1023) || (ch >= 2000 && ch <= 2023)
                            || (ch & KeyCode::FunctionMarker) != 0;
  if (ch >= 32 && ch <= 0x10ffff && !reserved_key)
  {
    std::string character = utf8_from_codepoint((uint32_t)ch);
    if (character.empty())
    {
      return;
    }
    // A selected name is replaced, the way a selected word behaves in the
    // buffer: the first character typed starts the name over.
    if (sidebar_rename_select_all)
    {
      input.clear();
      sidebar_rename_cursor = 0;
      sidebar_rename_select_all = false;
    }
    input.insert((size_t)sidebar_rename_cursor, character);
    sidebar_rename_cursor += (int)character.size();
    needs_redraw = true;
  }
}

void Editor::sidebar_handle_rename_ctrl(int ch)
{
  // Ctrl chords arrive either as the control byte (1, 3, 22) or as the letter
  // with the modifier flag set; both mean the same key here.
  int key = (ch >= 1 && ch <= 26) ? (ch - 1 + 'a') : ch;
  if (key >= 'A' && key <= 'Z')
  {
    key = key - 'A' + 'a';
  }
  if (key == 'a')
  {
    sidebar_rename_select_all = !sidebar_rename_input.empty();
    needs_redraw = true;
    return;
  }
  if (key == 'c')
  {
    if (!sidebar_rename_input.empty())
    {
      set_clipboard_text(sidebar_rename_input);
      set_message("Copied: " + sidebar_rename_input);
    }
    return;
  }
  if (key == 'v')
  {
    sidebar_handle_rename_paste(clipboard_for_paste());
  }
}

void Editor::sidebar_handle_rename_paste(const std::string &text)
{
  if (!sidebar_renaming || !ui_is_valid_utf8_sequence(text))
  {
    set_message("Paste a valid UTF-8 name", true);
    return;
  }

  std::string name;
  bool started = false;
  for (int i = 0; i < (int)text.size();)
  {
    const int length = ui_utf8_char_len(text, i);
    if (length <= 0)
    {
      set_message("Paste a valid UTF-8 name", true);
      return;
    }
    const unsigned char first = (unsigned char)text[(size_t)i];
    if (length == 1 && (first == '\n' || first == '\r'))
    {
      if (started)
      {
        break;
      }
      i += length;
      continue;
    }
    started = true;
    if (length == 1 && (first < 0x20 || first == 0x7f || first == '/' || first == '\\'))
    {
      i += length;
      continue;
    }
    name.append(text, (size_t)i, (size_t)length);
    i += length;
  }
  if (name.empty())
  {
    set_message("Paste a name without path separators", true);
    return;
  }

  if (sidebar_rename_select_all)
  {
    sidebar_rename_input.clear();
    sidebar_rename_cursor = 0;
    sidebar_rename_select_all = false;
  }
  sidebar_rename_input.insert((size_t)sidebar_rename_cursor, name);
  sidebar_rename_cursor += (int)name.size();
  needs_redraw = true;
}

bool Editor::sidebar_rename_caret_cell(int &x, int &y) const
{
  if (!sidebar_renaming || file_tree_selected < 0)
  {
    return false;
  }
  const size_t index = (size_t)file_tree_selected;
  if (index >= sidebar_render_cache_.rows.size())
  {
    return false;
  }
  const int window_row = file_tree_selected - file_tree_scroll;
  if (window_row < 0 || window_row >= sidebar_list_rows())
  {
    return false;
  }
  const jot_sidebar::Layout sections = sidebar_sections_layout();
  if (sections.explorer.y < 0)
  {
    return false;
  }
  // The field starts where the row's guides end, on the row below the pinned
  // root; the caret sits after the cells of the text before it.
  const int guide_cells = std::max(0, sidebar_render_cache_.rows[index].guide_cells);
  y = sections.explorer.y + 1 + window_row;
  x = sidebar_content_x() + 1 + guide_cells
      + std::min(sidebar_rename_visible_cells,
                 ui_range_cell_count(sidebar_rename_input, sidebar_rename_visible_start,
                                     sidebar_rename_cursor));
  return true;
}

void Editor::place_sidebar_rename_cursor()
{
  int x = 0;
  int y = 0;
  if (sidebar_rename_caret_cell(x, y))
  {
    ui->set_cursor(x, y, UICursorShape::Bar);
  }
  else
  {
    ui->hide_cursor();
  }
}

void Editor::handle_sidebar_mouse(int x, int y, bool is_click, bool is_double_click)
{
  if (!is_click)
    return;

  int rel_y = y - side_column_top();
  if (rel_y < 0)
    return;
  if (!explorer_only() && x < sidebar_activity_rail_width())
  {
    if (rel_y == 1)
    {
      active_sidebar_view = SIDEBAR_VIEW_EXPLORER;
      needs_redraw = true;
    }
    else if (rel_y == 3)
    {
      // The rail's git item is the git panel launcher (":gitpanel"), not a
      // switch of the sidebar's own view. The toggle refreshes the panel.
      toggle_git_panel();
    }
    return;
  }

  if (!explorer_only() && active_sidebar_view == SIDEBAR_VIEW_GIT)
  {
    std::vector<GitSidebarRow> git_rows = build_git_sidebar_rows();
    int sidebar_row = y - side_column_top() - 1;
    // Header above, footer on the column's last row: only the rows between them
    // hold list entries, so a click on either must not select one.
    if (sidebar_row < 0 || sidebar_row >= sidebar_list_rows())
      return;
    int row = sidebar_row + git_sidebar_scroll;
    if (row >= 0 && row < (int)git_rows.size())
    {
      git_sidebar_selected = row;
      open_file(git_rows[(size_t)row].path, !is_double_click);
      if (is_double_click)
      {
        focus_state = FOCUS_EDITOR;
      }
      needs_redraw = true;
    }
    return;
  }

  // The rows are the tree, with the root row pinned on top.
  const SidebarHit hit = sidebar_hit_test(y);
  if (hit.index == -2)
  {
    return;
  }
  focus_state = FOCUS_SIDEBAR;
  if (hit.index == 0)
  {
    file_tree_selected = -1;
    file_tree_scroll = 0;
    needs_redraw = true;
    return;
  }

  std::vector<FileNode *> flat;
  flatten_nodes_mut(file_tree, flat);
  const int row = sidebar_data_index(hit);
  if (row >= 0 && row < (int)flat.size())
  {
    FileNode *node = flat[(size_t)row];
    file_tree_selected = row;

    if (node->is_dir)
    {
      node->expanded = !node->expanded;
      if (node->expanded)
      {
        refresh_tree_children(*node);
      }
      invalidate_sidebar_tree_cache();
    }
    else
    {
      open_file(node->path, !is_double_click);
      if (is_double_click)
      {
        focus_state = FOCUS_EDITOR;
      }
    }
    needs_redraw = true;
  }
}
