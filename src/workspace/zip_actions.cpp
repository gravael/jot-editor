#include "base/zip_archive.h"
#include "core/editor.h"
#include "ui/text.h"

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <vector>

namespace
{
  namespace fs = std::filesystem;

  void flatten_zip_nodes(std::vector<FileNode> &nodes, std::vector<FileNode *> &flat)
  {
    for (FileNode &node : nodes)
    {
      flat.push_back(&node);
      if (node.is_dir && node.expanded)
      {
        flatten_zip_nodes(node.children, flat);
      }
    }
  }

  bool path_inside(const fs::path &path, const fs::path &root, fs::path &relative)
  {
    std::error_code ec;
    relative = fs::relative(path, root, ec);
    return !ec && !relative.empty() && *relative.begin() != "..";
  }

  std::vector<std::string> split_text_lines(const std::vector<unsigned char> &bytes)
  {
    std::vector<std::string> lines;
    std::string line;
    for (unsigned char byte : bytes)
    {
      if (byte == '\n')
      {
        if (!line.empty() && line.back() == '\r')
        {
          line.pop_back();
        }
        lines.push_back(std::move(line));
        line.clear();
      }
      else
      {
        line.push_back(static_cast<char>(byte));
      }
    }
    if (!line.empty())
    {
      if (line.back() == '\r')
      {
        line.pop_back();
      }
      lines.push_back(std::move(line));
    }
    if (lines.empty())
    {
      lines.emplace_back();
    }
    return lines;
  }

  struct ExtractionResult
  {
    bool success = false;
    std::string destination;
    std::string error;
  };
}

void Editor::open_zip_archive(const std::string &archive)
{
  std::vector<zip_archive::Entry> entries;
  std::string error;
  if (!zip_archive::list_children(archive, "", entries, error))
  {
    set_message("ZIP: " + error, true);
    return;
  }

  show_sidebar = true;
  active_sidebar_view = SIDEBAR_VIEW_EXPLORER;
  focus_state = FOCUS_SIDEBAR;
  if (file_tree.empty())
  {
    load_file_tree(root_dir);
  }

  std::error_code ec;
  fs::path root = fs::weakly_canonical(fs::u8path(root_dir), ec);
  if (ec)
  {
    ec.clear();
    root = fs::absolute(fs::u8path(root_dir), ec).lexically_normal();
  }
  fs::path archive_path = fs::weakly_canonical(fs::u8path(archive), ec);
  if (ec)
  {
    ec.clear();
    archive_path = fs::absolute(fs::u8path(archive), ec).lexically_normal();
  }

  FileNode *archive_node = nullptr;
  fs::path relative;
  if (!ec && path_inside(archive_path, root, relative))
  {
    std::vector<FileNode> *nodes = &file_tree;
    for (auto it = relative.begin(); it != relative.end(); ++it)
    {
      const std::string component = it->u8string();
      auto found = std::find_if(nodes->begin(), nodes->end(), [&](const FileNode &node) {
        return node.name == component;
      });
      if (found == nodes->end())
      {
        break;
      }
      archive_node = &*found;
      auto next = it;
      ++next;
      if (next == relative.end())
      {
        break;
      }
      if (!archive_node->is_dir)
      {
        archive_node = nullptr;
        break;
      }
      archive_node->expanded = true;
      if (archive_node->children.empty())
      {
        refresh_tree_children(*archive_node);
        if (!archive_node->expanded)
        {
          archive_node = nullptr;
          break;
        }
      }
      nodes = &archive_node->children;
    }
    if (archive_node && !archive_node->is_zip_archive)
    {
      archive_node = nullptr;
    }
  }

  if (!archive_node)
  {
    const std::string normalized = archive_path.empty() ? archive : archive_path.u8string();
    if (std::find(external_zip_mounts.begin(), external_zip_mounts.end(), normalized)
        == external_zip_mounts.end())
    {
      external_zip_mounts.push_back(normalized);
    }
    load_file_tree(root_dir);
    auto found = std::find_if(file_tree.begin(), file_tree.end(), [&](const FileNode &node) {
      return node.is_zip_archive && node.path == normalized;
    });
    if (found == file_tree.end())
    {
      set_message("ZIP: cannot add archive to the explorer", true);
      return;
    }
    archive_node = &*found;
  }

  archive_node->expanded = true;
  archive_node->zip_archive_path = archive;
  refresh_tree_children(*archive_node);
  if (!archive_node->expanded)
  {
    return;
  }

  std::vector<FileNode *> flat;
  flatten_zip_nodes(file_tree, flat);
  auto selected = std::find_if(flat.begin(), flat.end(), [&](const FileNode *node) {
    return node == archive_node;
  });
  if (selected != flat.end())
  {
    file_tree_selected = static_cast<int>(selected - flat.begin());
    file_tree_scroll = std::min(file_tree_scroll, file_tree_selected);
  }
  invalidate_sidebar_tree_cache();
  set_message("Opened ZIP: " + archive_node->name, false);
  needs_redraw = true;
}

void Editor::open_zip_entry(const std::string &archive, const std::string &entry)
{
  const std::string virtual_path = zip_archive::virtual_file_path(archive, entry);
  for (std::size_t i = 0; i < buffers.size(); ++i)
  {
    if (buffers[i].filepath != virtual_path)
    {
      continue;
    }
    current_buffer = static_cast<int>(i);
    auto &pane = get_pane();
    capture_pane_view(current_pane);
    pane.buffer_id = current_buffer;
    restore_pane_view(current_pane);
    if (std::find(pane.tab_buffer_ids.begin(), pane.tab_buffer_ids.end(), current_buffer)
        == pane.tab_buffer_ids.end())
    {
      pane.tab_buffer_ids.push_back(current_buffer);
    }
    reveal_tab_for_buffer(current_buffer);
    focus_state = FOCUS_EDITOR;
    needs_redraw = true;
    return;
  }

  std::vector<unsigned char> bytes;
  std::string error;
  if (!zip_archive::read_file(archive, entry, bytes, error))
  {
    if (error.find("preview is limited") != std::string::npos)
    {
      set_message(error + " (use Extract)", true);
      open_zip_extract_prompt(archive, entry);
    }
    else
    {
      set_message("ZIP: " + error, true);
    }
    return;
  }

  const std::string text(bytes.begin(), bytes.end());
  if (text.find('\0') != std::string::npos || !ui_is_valid_utf8_sequence(text))
  {
    set_message("Binary ZIP entry. Choose Extract to open it", true);
    open_zip_extract_prompt(archive, entry);
    return;
  }

  FileBuffer buffer{};
  buffer.filepath = virtual_path;
  buffer.zip_archive_path = archive;
  buffer.zip_entry_path = entry;
  buffer.lines = split_text_lines(bytes);
  buffer.read_only = true;
  buffer.modified = false;
  buffer.cursor = {0, 0};
  buffer.preferred_x = 0;
  buffer.selection = {{0, 0}, {0, 0}, false};
  buffer.scroll_offset = 0;
  buffer.scroll_x = 0;
  finish_open_file(std::move(buffer), virtual_path, false);
  focus_state = FOCUS_EDITOR;
}

void Editor::open_zip_extract_prompt(const std::string &archive, const std::string &entry)
{
  zip_extract_archive = archive;
  zip_extract_entry = entry;
  open_minibuffer(MINIBUFFER_ZIP_EXTRACT,
                  "Extract to: ",
                  zip_archive::default_extract_destination(archive));
}

void Editor::begin_zip_extract_for_selection()
{
  if (focus_state == FOCUS_SIDEBAR)
  {
    std::vector<FileNode *> flat;
    flatten_zip_nodes(file_tree, flat);
    if (file_tree_selected >= 0 && file_tree_selected < static_cast<int>(flat.size()))
    {
      const FileNode &node = *flat[static_cast<std::size_t>(file_tree_selected)];
      if (node.is_zip_archive || node.is_zip_entry)
      {
        open_zip_extract_prompt(node.zip_archive_path.empty() ? node.path : node.zip_archive_path,
                               node.zip_entry_path);
        return;
      }
    }
  }
  if (current_buffer >= 0 && current_buffer < static_cast<int>(buffers.size()))
  {
    const FileBuffer &buffer = buffers[static_cast<std::size_t>(current_buffer)];
    if (!buffer.zip_archive_path.empty())
    {
      open_zip_extract_prompt(buffer.zip_archive_path, buffer.zip_entry_path);
      return;
    }
    if (zip_archive::has_zip_extension(buffer.filepath))
    {
      open_zip_extract_prompt(buffer.filepath, "");
      return;
    }
  }
  set_message("Select a ZIP archive or one of its entries first", true);
}

void Editor::submit_zip_extract_prompt()
{
  const std::string archive = zip_extract_archive;
  const std::string entry = zip_extract_entry;
  std::string destination = minibuffer_input;
  close_minibuffer();
  if (destination.empty())
  {
    set_message("No extraction destination", true);
    return;
  }

  fs::path destination_path = fs::u8path(destination);
  if (destination_path.is_relative())
  {
    std::error_code ec;
    const fs::path base = (root_dir.empty() || root_dir == ".") ? fs::current_path(ec)
                                                                  : fs::u8path(root_dir);
    if (ec)
    {
      set_message("Cannot resolve extraction destination: " + ec.message(), true);
      return;
    }
    destination_path = base / destination_path;
  }
  destination = destination_path.lexically_normal().u8string();
  start_zip_extraction(archive, entry, destination);
}

void Editor::start_zip_extraction(const std::string &archive,
                                  const std::string &entry,
                                  const std::string &destination)
{
  if (!task_queue_)
  {
    set_message("ZIP extraction is unavailable", true);
    return;
  }
  const bool submitted = task_queue_->submit_val<ExtractionResult>(
      [archive, entry, destination]()
      {
        ExtractionResult result;
        result.destination = destination;
        result.success = zip_archive::extract_selection(
            archive, entry, destination, result.error);
        return result;
      },
      [this](ExtractionResult result)
      {
        if (!running)
        {
          return;
        }
        if (result.success)
        {
          set_message("Extracted ZIP to " + result.destination, false);
        }
        else
        {
          set_message("ZIP extraction failed: " + result.error, true);
        }
      });
  if (submitted)
  {
    set_message("Extracting ZIP...", false);
  }
  else
  {
    set_message("ZIP extraction could not be queued", true);
  }
}
