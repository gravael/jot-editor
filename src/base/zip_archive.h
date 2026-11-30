#ifndef JOT_BASE_ZIP_ARCHIVE_H
#define JOT_BASE_ZIP_ARCHIVE_H

#include <cstdint>
#include <string>
#include <vector>

namespace zip_archive
{
  struct Entry
  {
    std::string name;
    std::string path;
    std::uint64_t size = 0;
    bool is_directory = false;
    bool supported = true;
  };

  bool has_zip_extension(const std::string &path);
  std::string virtual_file_path(const std::string &archive, const std::string &entry);
  std::string default_extract_destination(const std::string &archive);

  bool list_children(const std::string &archive,
                     const std::string &directory,
                     std::vector<Entry> &children,
                     std::string &error);
  bool read_file(const std::string &archive,
                 const std::string &entry,
                 std::vector<unsigned char> &contents,
                 std::string &error);
  bool extract_selection(const std::string &archive,
                         const std::string &entry,
                         const std::string &destination,
                         std::string &error);
}

#endif
