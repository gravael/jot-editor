// Completion documentation, from the markdown servers send to the lines a
// terminal popup can paint.
#include "lsp/completion_docs.h"

#include <algorithm>
#include <cctype>

namespace
{
  std::string read_link_label(const std::string &line)
  {
    std::string out;
    out.reserve(line.size());
    for (size_t i = 0; i < line.size(); i++)
    {
      if (line[i] == '[')
      {
        const size_t close = line.find(']', i + 1);
        if (close != std::string::npos && close + 1 < line.size() && line[close + 1] == '(')
        {
          out += line.substr(i + 1, close - i - 1);
          i = line.find(')', close + 2);
          if (i == std::string::npos)
          {
            break;
          }
          continue;
        }
      }
      out.push_back(line[i]);
    }
    return out;
  }

  // One markdown line reduced to the text it shows; a list keeps its bullet.
  std::string plain_markdown_line(const std::string &raw)
  {
    std::string line = read_link_label(raw);
    size_t start = 0;
    while (start < line.size() && line[start] == ' ')
    {
      start++;
    }
    size_t marks = start;
    while (marks < line.size() && (line[marks] == '#' || line[marks] == '>'))
    {
      marks++;
    }
    if (marks > start)
    {
      while (marks < line.size() && line[marks] == ' ')
      {
        marks++;
      }
      line = line.substr(0, start) + line.substr(marks);
    }
    std::string out;
    out.reserve(line.size());
    for (char c : line)
    {
      if (c == '`' || c == '*')
      {
        continue;
      }
      out.push_back(c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t'))
    {
      out.pop_back();
    }
    return out;
  }

  void wrap_line(const std::string &line, int width, std::vector<std::string> &out)
  {
    size_t indent = 0;
    while (indent < line.size() && line[indent] == ' ')
    {
      indent++;
    }
    // A deep indent leaves too little room to read.
    indent = std::min(indent, (size_t)std::max(0, width / 3));
    const std::string prefix(indent, ' ');
    const std::string body = line.substr(indent);
    if (body.empty())
    {
      out.push_back("");
      return;
    }

    std::string current = prefix;
    size_t i = 0;
    while (i < body.size())
    {
      while (i < body.size() && body[i] == ' ')
      {
        i++;
      }
      if (i >= body.size())
      {
        break;
      }
      size_t end = body.find(' ', i);
      if (end == std::string::npos)
      {
        end = body.size();
      }
      std::string word = body.substr(i, end - i);
      i = end;
      // A word longer than the row is cut rather than dropped: a URL or an
      // identifier still reads as far as the popup can show.
      while ((int)word.size() > width - (int)prefix.size())
      {
        const size_t room = (size_t)std::max(1, width - (int)prefix.size());
        if ((int)current.size() > (int)prefix.size())
        {
          out.push_back(current);
          current = prefix;
        }
        out.push_back(prefix + word.substr(0, room));
        word = word.substr(room);
      }
      const bool empty = (int)current.size() == (int)prefix.size();
      if (!empty && (int)(current.size() + 1 + word.size()) > width)
      {
        out.push_back(current);
        current = prefix + word;
      }
      else
      {
        if (!empty)
        {
          current.push_back(' ');
        }
        current += word;
      }
    }
    if ((int)current.size() > (int)prefix.size())
    {
      out.push_back(current);
    }
    if (out.empty())
    {
      out.push_back("");
    }
  }
} // namespace

std::vector<std::string> lsp_completion_doc_lines(const std::string &markdown, int width)
{
  const int w = std::max(8, width);
  std::vector<std::string> out;
  bool in_code = false;
  size_t begin = 0;
  while (begin <= markdown.size())
  {
    size_t end = markdown.find('\n', begin);
    if (end == std::string::npos)
    {
      end = markdown.size();
    }
    std::string line = markdown.substr(begin, end - begin);
    begin = end + 1;
    if (!line.empty() && line.back() == '\r')
    {
      line.pop_back();
    }

    size_t first = line.find_first_not_of(' ');
    if (first != std::string::npos && line.compare(first, 3, "```") == 0)
    {
      in_code = !in_code;
      continue;
    }
    if (!in_code)
    {
      line = plain_markdown_line(line);
      // The popup draws its own rule; a markdown one would be a blank pair.
      std::string rule;
      for (char c : line)
      {
        if (c != ' ' && c != '-' && c != '=')
        {
          rule.push_back(c);
        }
      }
      if (rule.empty())
      {
        line.clear();
      }
    }

    if (line.empty())
    {
      if (!out.empty() && !out.back().empty())
      {
        out.push_back("");
      }
      continue;
    }
    wrap_line(line, w, out);
  }
  while (!out.empty() && out.back().empty())
  {
    out.pop_back();
  }
  return out;
}
