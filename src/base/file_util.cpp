#include "base/file_util.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace file_util
{
  template <typename Write>
  static std::string write_atomic(const std::string &path, Write write)
  {
    const fs::path target(path);
    const fs::path temporary = fs::path(path + ".jot-saving");

    std::error_code ec;
    {
      std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
      if (!out.is_open())
      {
        return "cannot write " + temporary.string();
      }
      write(out);
      out.close();
      if (!out.good())
      {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        return "write error";
      }
    }

    // Carry the mode over before the swap, so the file is never briefly readable
    // by nobody but its owner. A file that does not exist yet keeps whatever the
    // umask gave the temporary, which is what creating it directly would have.
    const fs::file_status existing = fs::status(target, ec);
    if (!ec && fs::exists(existing))
    {
      std::error_code chmod_error;
      fs::permissions(temporary, existing.permissions(), chmod_error);
    }

#ifdef _WIN32
    // There rename() refuses an existing destination, so the old file goes first.
    // That gap is the one thing this cannot make atomic there.
    std::error_code remove_error;
    fs::remove(target, remove_error);
#endif

    fs::rename(temporary, target, ec);
    if (ec)
    {
      std::error_code ignored;
      fs::remove(temporary, ignored);
      return "cannot replace " + path + ": " + ec.message();
    }
    return {};
  }
  std::string write_file_atomic(const std::string &path, const std::string &content)
  {
    return write_atomic(path, [&](std::ofstream &out)
    {
      out.write(content.data(), static_cast<std::streamsize>(content.size()));
    });
  }

  std::string write_lines_atomic(const std::string &path, const std::vector<std::string> &lines)
  {
    return write_atomic(path, [&](std::ofstream &out)
    {
      for (const auto &line : lines)
      {
        out.write(line.data(), static_cast<std::streamsize>(line.size()));
        out.put('\n');
        if (!out)
          break;
      }
    });
  }
} // namespace file_util
