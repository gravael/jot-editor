#ifndef TEXT_COMPLETION_DOCS_H
#define TEXT_COMPLETION_DOCS_H

#include <string>
#include <vector>

// One item's documentation as plain terminal lines: markdown reduced to its
// text, blank runs collapsed, every line wrapped to `width` cells.
std::vector<std::string> completion_doc_lines(const std::string &markdown, int width);

#endif
