#ifndef TEXT_CONTENT_VALIDATOR_H
#define TEXT_CONTENT_VALIDATOR_H

#include <cstddef>
#include <cstdint>

class TextContentValidator
{
public:
  bool append(const char *bytes, std::size_t size);
  bool finish() const;

private:
  bool supported_ = true;
  unsigned char continuation_bytes_ = 0;
  std::uint32_t codepoint_ = 0;
  std::uint32_t minimum_codepoint_ = 0;
};

#endif
