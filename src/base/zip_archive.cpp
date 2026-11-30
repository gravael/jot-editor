#include "zip_archive.h"

#include <miniz.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace zip_archive
{
  namespace
  {
    namespace fs = std::filesystem;

    constexpr std::size_t kMaxArchiveEntries = 100000;
    constexpr std::size_t kMaxEntryPathBytes = 4096;
    constexpr std::size_t kMaxEntryDepth = 128;
    constexpr std::uint64_t kMaxArchiveBytes = 2ULL * 1024 * 1024 * 1024;
    constexpr std::uint64_t kMaxPreviewBytes = 16ULL * 1024 * 1024;
    constexpr std::uint64_t kMaxExtractionBytes = 8ULL * 1024 * 1024 * 1024;
    constexpr std::size_t kMaxExtractionFiles = 100000;
    constexpr mz_uint32 kNoFileIndex = std::numeric_limits<mz_uint32>::max();

    std::string miniz_error(const char *prefix, mz_zip_archive *archive);

    class Reader
    {
    public:
      explicit Reader(const std::string &path)
      {
        std::error_code ec;
        const std::uint64_t archive_size = fs::file_size(path, ec);
        if (ec)
        {
          error_ = "Cannot read ZIP archive: " + ec.message();
          return;
        }
        if (archive_size > kMaxArchiveBytes)
        {
          error_ = "ZIP archive exceeds the 2 GiB index limit";
          return;
        }
        if (!mz_zip_reader_init_file(&archive_, path.c_str(), 0))
        {
          error_ = miniz_error("Cannot open ZIP archive", &archive_);
          return;
        }
        opened_ = true;
      }

      ~Reader()
      {
        if (opened_)
        {
          mz_zip_reader_end(&archive_);
        }
      }

      Reader(const Reader &) = delete;
      Reader &operator=(const Reader &) = delete;

      explicit operator bool() const { return opened_; }
      const std::string &error() const { return error_; }
      mz_zip_archive *get() { return &archive_; }

    private:
      mz_zip_archive archive_{};
      std::string error_;
      bool opened_ = false;
    };

    struct IndexedEntry
    {
      Entry entry;
      mz_uint32 file_index = kNoFileIndex;
      bool explicit_entry = false;
      bool encrypted = false;
    };

    std::string miniz_error(const char *prefix, mz_zip_archive *archive)
    {
      const char *detail = mz_zip_get_error_string(mz_zip_peek_last_error(archive));
      return std::string(prefix) + (detail && *detail ? ": " + std::string(detail) : "");
    }

    std::string lowercase_ascii(std::string_view value)
    {
      std::string result(value);
      std::transform(result.begin(), result.end(), result.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
      });
      return result;
    }

    bool reserved_windows_name(std::string_view component)
    {
      const std::string lower = lowercase_ascii(component);
      const std::size_t dot = lower.find('.');
      const std::string stem = lower.substr(0, dot);
      if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
      {
        return true;
      }
      if (stem.size() == 4 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0)
          && stem[3] >= '1' && stem[3] <= '9')
      {
        return true;
      }
      return false;
    }

    bool normalize_entry_path(std::string raw,
                              bool directory,
                              std::string &normalized,
                              std::string &error)
    {
      if (raw.empty() || raw.size() > kMaxEntryPathBytes)
      {
        error = "ZIP contains an empty or oversized entry path";
        return false;
      }
      std::replace(raw.begin(), raw.end(), '\\', '/');
      if (raw.front() == '/' || (raw.size() >= 2 && std::isalpha((unsigned char)raw[0])
                                 && raw[1] == ':'))
      {
        error = "ZIP contains an absolute entry path";
        return false;
      }
      if (directory && raw.back() == '/')
      {
        raw.pop_back();
      }
      if (raw.empty())
      {
        error = "ZIP contains an invalid root directory entry";
        return false;
      }

      std::size_t depth = 0;
      std::size_t start = 0;
      while (start <= raw.size())
      {
        const std::size_t slash = raw.find('/', start);
        const std::size_t end = slash == std::string::npos ? raw.size() : slash;
        const std::string_view component(raw.data() + start, end - start);
        if (component.empty() || component == "." || component == ".."
            || component.find(':') != std::string_view::npos
            || component.find_first_of("<>|?*\"") != std::string_view::npos
            || component.back() == '.' || component.back() == ' '
            || reserved_windows_name(component))
        {
          error = "ZIP contains an unsafe entry path";
          return false;
        }
        if (++depth > kMaxEntryDepth)
        {
          error = "ZIP entry path exceeds the 128-level depth limit";
          return false;
        }
        if (slash == std::string::npos)
        {
          break;
        }
        start = slash + 1;
      }
      normalized = std::move(raw);
      return true;
    }

    bool read_full_name(mz_zip_archive *archive,
                        mz_uint32 index,
                        std::string &name,
                        std::string &error)
    {
      const mz_uint needed = mz_zip_reader_get_filename(archive, index, nullptr, 0);
      if (needed == 0 || needed > kMaxEntryPathBytes)
      {
        error = "ZIP contains an empty or oversized entry path";
        return false;
      }
      std::vector<char> buffer((std::size_t)needed + 1, '\0');
      const mz_uint written = mz_zip_reader_get_filename(
          archive, index, buffer.data(), static_cast<mz_uint>(buffer.size()));
      if (written != needed)
      {
        error = "Cannot read a ZIP entry name";
        return false;
      }
      name.assign(buffer.data(), written);
      return true;
    }

    bool entry_is_safe_type(const mz_zip_archive_file_stat &stat,
                            bool directory,
                            std::string &error)
    {
      const unsigned int made_by_os = stat.m_version_made_by >> 8;
      if (made_by_os == 3)
      {
        const unsigned int mode = stat.m_external_attr >> 16;
        const unsigned int type = mode & 0170000;
        if (type == 0120000 || (type != 0 && type != 0100000 && type != 0040000))
        {
          error = "ZIP contains a symbolic link or special file";
          return false;
        }
        if ((type == 0040000) != directory && type != 0)
        {
          error = "ZIP entry type conflicts with its filename";
          return false;
        }
      }
      return true;
    }

    bool scan_archive(mz_zip_archive *archive,
                      std::vector<IndexedEntry> &entries,
                      std::string &error)
    {
      const mz_uint count = mz_zip_reader_get_num_files(archive);
      if (count > kMaxArchiveEntries)
      {
        error = "ZIP contains more than 100,000 entries";
        return false;
      }

      std::unordered_map<std::string, std::size_t> exact_paths;
      std::unordered_map<std::string, std::string> portable_paths;
      entries.clear();
      entries.reserve(count);

      auto add_directory = [&](const std::string &path,
                               mz_uint32 index,
                               bool explicit_entry,
                               bool supported,
                               bool encrypted,
                               std::uint64_t size) {
        auto found = exact_paths.find(path);
        if (found != exact_paths.end())
        {
          IndexedEntry &existing = entries[found->second];
          if (!existing.entry.is_directory || (explicit_entry && existing.explicit_entry))
          {
            error = "ZIP contains duplicate or conflicting entry paths";
            return false;
          }
          if (explicit_entry)
          {
            existing.file_index = index;
            existing.explicit_entry = true;
            existing.entry.supported = supported;
            existing.encrypted = encrypted;
            existing.entry.size = size;
          }
          return true;
        }
        const std::string portable = lowercase_ascii(path);
        auto portable_found = portable_paths.find(portable);
        if (portable_found != portable_paths.end() && portable_found->second != path)
        {
          error = "ZIP contains paths that collide on case-insensitive filesystems";
          return false;
        }
        portable_paths.emplace(portable, path);
        IndexedEntry entry;
        entry.entry.path = path;
        entry.entry.name = fs::u8path(path).filename().u8string();
        entry.entry.is_directory = true;
        entry.entry.supported = true;
        entry.file_index = index;
        entry.explicit_entry = explicit_entry;
        entry.encrypted = encrypted;
        entry.entry.size = size;
        exact_paths.emplace(path, entries.size());
        entries.push_back(std::move(entry));
        return true;
      };

      for (mz_uint32 index = 0; index < count; index++)
      {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(archive, index, &stat))
        {
          error = miniz_error("Cannot read ZIP entry metadata", archive);
          return false;
        }
        std::string raw_name;
        if (!read_full_name(archive, index, raw_name, error))
        {
          return false;
        }
        const bool directory = stat.m_is_directory || raw_name.back() == '/'
                               || raw_name.back() == '\\';
        std::string path;
        if (!normalize_entry_path(raw_name, directory, path, error)
            || !entry_is_safe_type(stat, directory, error))
        {
          return false;
        }
        const bool encrypted = stat.m_is_encrypted != 0;
        const bool supported = stat.m_is_supported != 0;

        std::size_t slash = path.find('/');
        while (slash != std::string::npos)
        {
          if (!add_directory(path.substr(0, slash), kNoFileIndex, false, true, false, 0))
          {
            return false;
          }
          slash = path.find('/', slash + 1);
        }

        if (directory)
        {
          if (!add_directory(path, index, true, supported, encrypted, stat.m_uncomp_size))
          {
            return false;
          }
          continue;
        }

        auto found = exact_paths.find(path);
        if (found != exact_paths.end())
        {
          error = "ZIP contains duplicate or conflicting entry paths";
          return false;
        }
        const std::string portable = lowercase_ascii(path);
        auto portable_found = portable_paths.find(portable);
        if (portable_found != portable_paths.end() && portable_found->second != path)
        {
          error = "ZIP contains paths that collide on case-insensitive filesystems";
          return false;
        }
        portable_paths.emplace(portable, path);
        IndexedEntry entry;
        entry.entry.path = path;
        entry.entry.name = fs::u8path(path).filename().u8string();
        entry.entry.size = stat.m_uncomp_size;
        entry.entry.supported = supported;
        entry.file_index = index;
        entry.explicit_entry = true;
        entry.encrypted = encrypted;
        exact_paths.emplace(path, entries.size());
        entries.push_back(std::move(entry));
      }

      return true;
    }

    std::string archive_error(const IndexedEntry &entry)
    {
      if (entry.encrypted)
      {
        return "This ZIP entry is encrypted and cannot be opened";
      }
      return "This ZIP entry uses an unsupported compression method";
    }

    std::vector<Entry> find_selection(const std::vector<IndexedEntry> &entries,
                                      const std::string &selection,
                                      std::string &error)
    {
      const IndexedEntry *selected = nullptr;
      for (const IndexedEntry &entry : entries)
      {
        if (entry.entry.path == selection)
        {
          selected = &entry;
          break;
        }
      }
      if (!selection.empty() && !selected)
      {
        error = "ZIP entry no longer exists";
        return {};
      }
      if (selected && !selected->entry.is_directory)
      {
        return {selected->entry};
      }
      if (selected && !selected->entry.supported)
      {
        error = archive_error(*selected);
        return {};
      }

      std::vector<Entry> children;
      const std::string prefix = selection.empty() ? std::string() : selection + "/";
      for (const IndexedEntry &entry : entries)
      {
        if (entry.entry.path == selection || entry.entry.path.compare(0, prefix.size(), prefix) != 0)
        {
          continue;
        }
        children.push_back(entry.entry);
      }
      return children;
    }

    class OutputFile
    {
    public:
      bool open_exclusive(const fs::path &path)
      {
#ifdef _WIN32
        handle_ = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
        return handle_ != INVALID_HANDLE_VALUE;
#else
        int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        descriptor_ = ::open(path.c_str(), flags, 0600);
        return descriptor_ >= 0;
#endif
      }

      ~OutputFile() { close(); }

      void close()
      {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE)
        {
          CloseHandle(handle_);
          handle_ = INVALID_HANDLE_VALUE;
        }
#else
        if (descriptor_ >= 0)
        {
          ::close(descriptor_);
          descriptor_ = -1;
        }
#endif
      }

      std::size_t write(std::uint64_t offset, const void *data, std::size_t size)
      {
        if (offset != written_)
        {
          return 0;
        }
        const auto *bytes = static_cast<const unsigned char *>(data);
        std::size_t total = 0;
        while (total < size)
        {
#ifdef _WIN32
          const DWORD chunk = static_cast<DWORD>(
              std::min<std::size_t>(size - total, std::numeric_limits<DWORD>::max()));
          DWORD written = 0;
          if (!WriteFile(handle_, bytes + total, chunk, &written, nullptr) || written == 0)
          {
            return 0;
          }
          total += written;
#else
          const ssize_t written = ::write(descriptor_, bytes + total, size - total);
          if (written < 0 && errno == EINTR)
          {
            continue;
          }
          if (written <= 0)
          {
            return 0;
          }
          total += static_cast<std::size_t>(written);
#endif
        }
        written_ += total;
        return total;
      }

    private:
#ifdef _WIN32
      HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
      int descriptor_ = -1;
#endif
      std::uint64_t written_ = 0;
    };

    std::size_t write_callback(void *opaque,
                               mz_uint64 offset,
                               const void *buffer,
                               std::size_t size)
    {
      return static_cast<OutputFile *>(opaque)->write(offset, buffer, size);
    }

    bool make_output_directory(const fs::path &path,
                               std::vector<fs::path> &created_directories,
                               std::unordered_set<std::string> &created_set,
                               std::string &error)
    {
      const std::string key = path.lexically_normal().string();
      if (created_set.find(key) != created_set.end())
      {
        return true;
      }
      std::error_code ec;
      if (!fs::create_directory(path, ec))
      {
        error = "Cannot create extraction folder " + path.string() + ": "
                + (ec ? ec.message() : "it already exists");
        return false;
      }
      created_set.insert(key);
      created_directories.push_back(path);
      return true;
    }

    bool ensure_parent_directories(const fs::path &root,
                                   const fs::path &relative_parent,
                                   std::vector<fs::path> &created_directories,
                                   std::unordered_set<std::string> &created_set,
                                   std::string &error)
    {
      fs::path current = root;
      for (const fs::path &component : relative_parent)
      {
        if (component.empty() || component == ".")
        {
          continue;
        }
        current /= component;
        if (!make_output_directory(current, created_directories, created_set, error))
        {
          return false;
        }
      }
      return true;
    }

    void rollback(const std::vector<fs::path> &files,
                  const std::vector<fs::path> &directories)
    {
      std::error_code ec;
      for (auto it = files.rbegin(); it != files.rend(); ++it)
      {
        fs::remove(*it, ec);
        ec.clear();
      }
      for (auto it = directories.rbegin(); it != directories.rend(); ++it)
      {
        fs::remove(*it, ec);
        ec.clear();
      }
    }
  }

  bool has_zip_extension(const std::string &path)
  {
    return lowercase_ascii(fs::path(path).extension().string()) == ".zip";
  }

  std::string virtual_file_path(const std::string &archive, const std::string &entry)
  {
    static constexpr char hex[] = "0123456789abcdef";
    std::string key = "zip://";
    key.reserve(6 + archive.size() * 2 + entry.size() + 2);
    for (unsigned char byte : archive)
    {
      key.push_back(hex[byte >> 4]);
      key.push_back(hex[byte & 15]);
    }
    key += "!/";
    key += entry;
    return key;
  }

  std::string default_extract_destination(const std::string &archive)
  {
    const fs::path archive_path = fs::u8path(archive);
    const std::string stem = archive_path.stem().u8string();
    return (archive_path.parent_path() / (stem + "-extracted")).u8string();
  }

  bool list_children(const std::string &archive,
                     const std::string &directory,
                     std::vector<Entry> &children,
                     std::string &error)
  {
    Reader reader(archive);
    if (!reader)
    {
      error = reader.error();
      return false;
    }
    std::vector<IndexedEntry> entries;
    if (!scan_archive(reader.get(), entries, error))
    {
      return false;
    }

    std::string prefix = directory;
    if (!prefix.empty() && prefix.back() == '/')
    {
      prefix.pop_back();
    }
    if (!prefix.empty())
    {
      const auto selected = std::find_if(entries.begin(), entries.end(), [&](const IndexedEntry &e) {
        return e.entry.path == prefix;
      });
      if (selected == entries.end() || !selected->entry.is_directory)
      {
        error = "ZIP folder no longer exists";
        return false;
      }
    }

    children.clear();
    const std::string parent_prefix = prefix.empty() ? std::string() : prefix + "/";
    for (const IndexedEntry &entry : entries)
    {
      if (entry.entry.path.compare(0, parent_prefix.size(), parent_prefix) != 0
          || entry.entry.path == prefix)
      {
        continue;
      }
      const std::string_view remainder(entry.entry.path.data() + parent_prefix.size(),
                                       entry.entry.path.size() - parent_prefix.size());
      if (remainder.empty() || remainder.find('/') != std::string_view::npos)
      {
        continue;
      }
      children.push_back(entry.entry);
    }
    std::sort(children.begin(), children.end(), [](const Entry &left, const Entry &right) {
      if (left.is_directory != right.is_directory)
      {
        return left.is_directory;
      }
      return lowercase_ascii(left.name) < lowercase_ascii(right.name);
    });
    return true;
  }

  bool read_file(const std::string &archive,
                 const std::string &entry,
                 std::vector<unsigned char> &contents,
                 std::string &error)
  {
    Reader reader(archive);
    if (!reader)
    {
      error = reader.error();
      return false;
    }
    std::vector<IndexedEntry> entries;
    if (!scan_archive(reader.get(), entries, error))
    {
      return false;
    }
    auto selected = std::find_if(entries.begin(), entries.end(), [&](const IndexedEntry &candidate) {
      return candidate.entry.path == entry;
    });
    if (selected == entries.end() || selected->entry.is_directory)
    {
      error = "ZIP file no longer exists";
      return false;
    }
    if (!selected->entry.supported || selected->encrypted)
    {
      error = archive_error(*selected);
      return false;
    }
    if (selected->entry.size > kMaxPreviewBytes)
    {
      error = "ZIP text preview is limited to 16 MiB; extract this entry to open it";
      return false;
    }

    contents.assign(static_cast<std::size_t>(selected->entry.size), 0);
    unsigned char empty = 0;
    void *buffer = contents.empty() ? static_cast<void *>(&empty)
                                    : static_cast<void *>(contents.data());
    if (!mz_zip_reader_extract_to_mem(reader.get(), selected->file_index, buffer,
                                      std::max<std::size_t>(1, contents.size()), 0))
    {
      contents.clear();
      error = miniz_error("Cannot extract ZIP entry", reader.get());
      return false;
    }
    return true;
  }

  bool extract_selection(const std::string &archive,
                         const std::string &entry,
                         const std::string &destination,
                         std::string &error)
  {
    Reader reader(archive);
    if (!reader)
    {
      error = reader.error();
      return false;
    }
    std::vector<IndexedEntry> entries;
    if (!scan_archive(reader.get(), entries, error))
    {
      return false;
    }

    const IndexedEntry *selected = nullptr;
    if (!entry.empty())
    {
      auto found = std::find_if(entries.begin(), entries.end(), [&](const IndexedEntry &candidate) {
        return candidate.entry.path == entry;
      });
      if (found == entries.end())
      {
        error = "ZIP entry no longer exists";
        return false;
      }
      selected = &*found;
      if (!selected->entry.supported || selected->encrypted)
      {
        error = archive_error(*selected);
        return false;
      }
    }

    std::vector<const IndexedEntry *> selected_entries;
    std::uint64_t total_size = 0;
    const bool selected_file = selected && !selected->entry.is_directory;
    const std::string subtree_prefix = selected && selected->entry.is_directory
                                           ? selected->entry.path + "/"
                                           : std::string();
    for (const IndexedEntry &candidate : entries)
    {
      const bool matches = !selected
                               || candidate.entry.path == selected->entry.path
                               || (selected->entry.is_directory
                                   && candidate.entry.path.compare(0, subtree_prefix.size(),
                                                                  subtree_prefix) == 0);
      if (!matches)
      {
        continue;
      }
      if (!candidate.entry.supported || candidate.encrypted)
      {
        error = archive_error(candidate);
        return false;
      }
      if (!candidate.entry.is_directory)
      {
        if (candidate.entry.size > kMaxExtractionBytes - total_size)
        {
          error = "ZIP selection exceeds the 8 GiB extraction limit";
          return false;
        }
        total_size += candidate.entry.size;
        selected_entries.push_back(&candidate);
        if (selected_entries.size() > kMaxExtractionFiles)
        {
          error = "ZIP selection contains more than 100,000 files";
          return false;
        }
      }
      else if (!selected_file)
      {
        selected_entries.push_back(&candidate);
      }
    }
    if (selected && !selected->entry.is_directory && selected_entries.empty())
    {
      error = "ZIP file no longer exists";
      return false;
    }

    std::error_code absolute_ec;
    const fs::path destination_path = fs::absolute(fs::u8path(destination), absolute_ec)
                                          .lexically_normal();
    if (absolute_ec)
    {
      error = "Cannot resolve extraction destination: " + absolute_ec.message();
      return false;
    }
    if (destination.empty() || !destination_path.has_filename())
    {
      error = "Choose a destination folder";
      return false;
    }
    std::error_code ec;
    if (!fs::is_directory(destination_path.parent_path(), ec) || ec)
    {
      error = "The extraction destination's parent folder must already exist";
      return false;
    }

    std::vector<fs::path> created_files;
    std::vector<fs::path> created_directories;
    std::unordered_set<std::string> created_directory_set;
    const fs::path destination_root = destination_path.lexically_normal();
    if (!make_output_directory(destination_root, created_directories,
                               created_directory_set, error))
    {
      return false;
    }

    auto output_relative_path = [&](const IndexedEntry &candidate) {
      if (!selected)
      {
        return fs::u8path(candidate.entry.path);
      }
      if (selected_file)
      {
        return fs::u8path(selected->entry.name);
      }
      const std::string selected_name = selected->entry.name;
      if (candidate.entry.path == selected->entry.path)
      {
        return fs::u8path(selected_name);
      }
      return fs::u8path(selected_name)
             / fs::u8path(candidate.entry.path.substr(subtree_prefix.size()));
    };

    for (const IndexedEntry *candidate : selected_entries)
    {
      const fs::path relative = output_relative_path(*candidate);
      const fs::path output = destination_root / relative;
      if (candidate->entry.is_directory)
      {
        if (!ensure_parent_directories(destination_root, relative,
                                       created_directories, created_directory_set, error)
            || !make_output_directory(output, created_directories,
                                     created_directory_set, error))
        {
          rollback(created_files, created_directories);
          return false;
        }
        continue;
      }

      if (!ensure_parent_directories(destination_root, relative.parent_path(),
                                     created_directories, created_directory_set, error))
      {
        rollback(created_files, created_directories);
        return false;
      }
      OutputFile output_file;
      if (!output_file.open_exclusive(output))
      {
        error = "Cannot create extracted file " + output.string();
        rollback(created_files, created_directories);
        return false;
      }
      created_files.push_back(output);
      if (!mz_zip_reader_extract_to_callback(reader.get(), candidate->file_index,
                                             write_callback, &output_file, 0))
      {
        output_file.close();
        error = miniz_error("Cannot extract ZIP entry", reader.get());
        rollback(created_files, created_directories);
        return false;
      }
      output_file.close();
    }
    return true;
  }
}
