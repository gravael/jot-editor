#include "base/text_content_validator.h"

bool TextContentValidator::append(const char *bytes, std::size_t size)
{
  if (!supported_)
  {
    return false;
  }

  for (std::size_t i = 0; i < size; i++)
  {
    const auto byte = static_cast<unsigned char>(bytes[i]);
    if (continuation_bytes_ > 0)
    {
      if ((byte & 0xC0) != 0x80)
      {
        supported_ = false;
        return false;
      }

      codepoint_ = (codepoint_ << 6) | (byte & 0x3F);
      continuation_bytes_--;
      if (continuation_bytes_ == 0
          && (codepoint_ < minimum_codepoint_ || codepoint_ > 0x10FFFF
              || (codepoint_ >= 0xD800 && codepoint_ <= 0xDFFF)
              || (codepoint_ >= 0x80 && codepoint_ <= 0x9F)))
      {
        supported_ = false;
        return false;
      }
      continue;
    }

    if (byte < 0x80)
    {
      if ((byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r') || byte == 0x7F)
      {
        supported_ = false;
        return false;
      }
      continue;
    }

    if (byte >= 0xC2 && byte <= 0xDF)
    {
      continuation_bytes_ = 1;
      codepoint_ = byte & 0x1F;
      minimum_codepoint_ = 0x80;
    }
    else if (byte >= 0xE0 && byte <= 0xEF)
    {
      continuation_bytes_ = 2;
      codepoint_ = byte & 0x0F;
      minimum_codepoint_ = 0x800;
    }
    else if (byte >= 0xF0 && byte <= 0xF4)
    {
      continuation_bytes_ = 3;
      codepoint_ = byte & 0x07;
      minimum_codepoint_ = 0x10000;
    }
    else
    {
      supported_ = false;
      return false;
    }
  }

  return true;
}

bool TextContentValidator::finish() const
{
  return supported_ && continuation_bytes_ == 0;
}
