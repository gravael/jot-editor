#include "base/msgpack.h"

#include <cstring>
#include <limits>

namespace jot_msgpack
{
namespace
{
  constexpr int kMaxDecodeDepth = 64;
  constexpr size_t kMaxPayloadBytes = 64u * 1024u * 1024u; // 64 MiB safety cap

  inline void push_u8(std::vector<uint8_t> &out, uint8_t v)
  {
    out.push_back(v);
  }
  inline void push_u16(std::vector<uint8_t> &out, uint16_t v)
  {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
  }
  inline void push_u32(std::vector<uint8_t> &out, uint32_t v)
  {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
  }
  inline void push_u64(std::vector<uint8_t> &out, uint64_t v)
  {
    for (int shift = 56; shift >= 0; shift -= 8)
    {
      out.push_back(static_cast<uint8_t>((v >> shift) & 0xFF));
    }
  }

  inline uint16_t read_u16(const uint8_t *p)
  {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
  }
  inline uint32_t read_u32(const uint8_t *p)
  {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16)
           | (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
  }
  inline uint64_t read_u64(const uint8_t *p)
  {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
    {
      v = (v << 8) | static_cast<uint64_t>(p[i]);
    }
    return v;
  }

  void encode_uint(uint64_t v, std::vector<uint8_t> &out)
  {
    if (v <= 0x7Fu)
    {
      push_u8(out, static_cast<uint8_t>(v));
    }
    else if (v <= 0xFFu)
    {
      push_u8(out, 0xCC);
      push_u8(out, static_cast<uint8_t>(v));
    }
    else if (v <= 0xFFFFu)
    {
      push_u8(out, 0xCD);
      push_u16(out, static_cast<uint16_t>(v));
    }
    else if (v <= 0xFFFFFFFFu)
    {
      push_u8(out, 0xCE);
      push_u32(out, static_cast<uint32_t>(v));
    }
    else
    {
      push_u8(out, 0xCF);
      push_u64(out, v);
    }
  }

  void encode_int(int64_t v, std::vector<uint8_t> &out)
  {
    if (v >= 0)
    {
      encode_uint(static_cast<uint64_t>(v), out);
      return;
    }
    if (v >= -32)
    {
      push_u8(out, static_cast<uint8_t>(static_cast<int8_t>(v)));
    }
    else if (v >= std::numeric_limits<int8_t>::min())
    {
      push_u8(out, 0xD0);
      push_u8(out, static_cast<uint8_t>(static_cast<int8_t>(v)));
    }
    else if (v >= std::numeric_limits<int16_t>::min())
    {
      push_u8(out, 0xD1);
      push_u16(out, static_cast<uint16_t>(static_cast<int16_t>(v)));
    }
    else if (v >= std::numeric_limits<int32_t>::min())
    {
      push_u8(out, 0xD2);
      push_u32(out, static_cast<uint32_t>(static_cast<int32_t>(v)));
    }
    else
    {
      push_u8(out, 0xD3);
      push_u64(out, static_cast<uint64_t>(v));
    }
  }

  DecodeStatus decode_impl(
      const uint8_t *data, size_t len, size_t &pos, Value &out, int depth)
  {
    if (depth > kMaxDecodeDepth)
      return DecodeStatus::Error;
    if (pos >= len)
      return DecodeStatus::Incomplete;

    const uint8_t tag = data[pos++];

    if (tag <= 0x7Fu)
    {
      out = Value::uinteger(tag);
      return DecodeStatus::Ok;
    }
    if (tag >= 0xE0u)
    {
      out = Value::integer(static_cast<int8_t>(tag));
      return DecodeStatus::Ok;
    }

    auto read_bytes = [&](size_t n, std::string &dst) -> DecodeStatus
    {
      if (n > kMaxPayloadBytes)
        return DecodeStatus::Error;
      if (len - pos < n)
        return DecodeStatus::Incomplete;
      dst.assign(reinterpret_cast<const char *>(data + pos), n);
      pos += n;
      return DecodeStatus::Ok;
    };

    auto read_bin = [&](size_t n, std::vector<uint8_t> &dst) -> DecodeStatus
    {
      if (n > kMaxPayloadBytes)
        return DecodeStatus::Error;
      if (len - pos < n)
        return DecodeStatus::Incomplete;
      dst.assign(data + pos, data + pos + n);
      pos += n;
      return DecodeStatus::Ok;
    };

    auto read_array = [&](size_t count) -> DecodeStatus
    {
      if (count > kMaxPayloadBytes / 2)
        return DecodeStatus::Error;
      out = Value::array();
      out.arr.reserve(count < 1024 ? count : 1024);
      for (size_t i = 0; i < count; i++)
      {
        Value elem;
        const DecodeStatus st = decode_impl(data, len, pos, elem, depth + 1);
        if (st != DecodeStatus::Ok)
          return st;
        out.arr.push_back(std::move(elem));
      }
      return DecodeStatus::Ok;
    };

    auto read_map = [&](size_t count) -> DecodeStatus
    {
      if (count > kMaxPayloadBytes / 4)
        return DecodeStatus::Error;
      out = Value::object();
      out.map.reserve(count < 1024 ? count : 1024);
      for (size_t i = 0; i < count; i++)
      {
        Value k;
        Value v;
        DecodeStatus st = decode_impl(data, len, pos, k, depth + 1);
        if (st != DecodeStatus::Ok)
          return st;
        st = decode_impl(data, len, pos, v, depth + 1);
        if (st != DecodeStatus::Ok)
          return st;
        out.map.emplace_back(std::move(k), std::move(v));
      }
      return DecodeStatus::Ok;
    };

    auto read_ext = [&](size_t n) -> DecodeStatus
    {
      if (n > kMaxPayloadBytes)
        return DecodeStatus::Error;
      if (len - pos < 1 + n)
        return DecodeStatus::Incomplete;
      out = Value{};
      out.type = Type::Ext;
      out.ext_type = static_cast<int8_t>(data[pos++]);
      out.bin.assign(data + pos, data + pos + n);
      pos += n;
      return DecodeStatus::Ok;
    };

    if ((tag & 0xF0u) == 0x80u)
      return read_map(tag & 0x0Fu);
    if ((tag & 0xF0u) == 0x90u)
      return read_array(tag & 0x0Fu);
    if ((tag & 0xE0u) == 0xA0u)
    {
      out = Value{};
      out.type = Type::Str;
      return read_bytes(tag & 0x1Fu, out.s);
    }

    switch (tag)
    {
    case 0xC0:
      out = Value::nil();
      return DecodeStatus::Ok;
    case 0xC1:
      return DecodeStatus::Error; // never used in msgpack spec
    case 0xC2:
      out = Value::boolean(false);
      return DecodeStatus::Ok;
    case 0xC3:
      out = Value::boolean(true);
      return DecodeStatus::Ok;
    case 0xC4:
    {
      if (len - pos < 1)
        return DecodeStatus::Incomplete;
      const size_t n = data[pos++];
      out = Value{};
      out.type = Type::Bin;
      return read_bin(n, out.bin);
    }
    case 0xC5:
    {
      if (len - pos < 2)
        return DecodeStatus::Incomplete;
      const size_t n = read_u16(data + pos);
      pos += 2;
      out = Value{};
      out.type = Type::Bin;
      return read_bin(n, out.bin);
    }
    case 0xC6:
    {
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      const size_t n = read_u32(data + pos);
      pos += 4;
      out = Value{};
      out.type = Type::Bin;
      return read_bin(n, out.bin);
    }
    case 0xC7:
    {
      if (len - pos < 1)
        return DecodeStatus::Incomplete;
      const size_t n = data[pos++];
      return read_ext(n);
    }
    case 0xC8:
    {
      if (len - pos < 2)
        return DecodeStatus::Incomplete;
      const size_t n = read_u16(data + pos);
      pos += 2;
      return read_ext(n);
    }
    case 0xC9:
    {
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      const size_t n = read_u32(data + pos);
      pos += 4;
      return read_ext(n);
    }
    case 0xCA:
    {
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      const uint32_t bits = read_u32(data + pos);
      pos += 4;
      float fv = 0.0f;
      std::memcpy(&fv, &bits, sizeof(fv));
      out = Value::floating(static_cast<double>(fv));
      return DecodeStatus::Ok;
    }
    case 0xCB:
    {
      if (len - pos < 8)
        return DecodeStatus::Incomplete;
      const uint64_t bits = read_u64(data + pos);
      pos += 8;
      double dv = 0.0;
      std::memcpy(&dv, &bits, sizeof(dv));
      out = Value::floating(dv);
      return DecodeStatus::Ok;
    }
    case 0xCC:
      if (len - pos < 1)
        return DecodeStatus::Incomplete;
      out = Value::uinteger(data[pos++]);
      return DecodeStatus::Ok;
    case 0xCD:
      if (len - pos < 2)
        return DecodeStatus::Incomplete;
      out = Value::uinteger(read_u16(data + pos));
      pos += 2;
      return DecodeStatus::Ok;
    case 0xCE:
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      out = Value::uinteger(read_u32(data + pos));
      pos += 4;
      return DecodeStatus::Ok;
    case 0xCF:
      if (len - pos < 8)
        return DecodeStatus::Incomplete;
      out = Value::uinteger(read_u64(data + pos));
      pos += 8;
      return DecodeStatus::Ok;
    case 0xD0:
      if (len - pos < 1)
        return DecodeStatus::Incomplete;
      out = Value::integer(static_cast<int8_t>(data[pos++]));
      return DecodeStatus::Ok;
    case 0xD1:
      if (len - pos < 2)
        return DecodeStatus::Incomplete;
      out = Value::integer(static_cast<int16_t>(read_u16(data + pos)));
      pos += 2;
      return DecodeStatus::Ok;
    case 0xD2:
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      out = Value::integer(static_cast<int32_t>(read_u32(data + pos)));
      pos += 4;
      return DecodeStatus::Ok;
    case 0xD3:
      if (len - pos < 8)
        return DecodeStatus::Incomplete;
      out = Value::integer(static_cast<int64_t>(read_u64(data + pos)));
      pos += 8;
      return DecodeStatus::Ok;
    case 0xD4:
      return read_ext(1);
    case 0xD5:
      return read_ext(2);
    case 0xD6:
      return read_ext(4);
    case 0xD7:
      return read_ext(8);
    case 0xD8:
      return read_ext(16);
    case 0xD9:
    {
      if (len - pos < 1)
        return DecodeStatus::Incomplete;
      const size_t n = data[pos++];
      out = Value{};
      out.type = Type::Str;
      return read_bytes(n, out.s);
    }
    case 0xDA:
    {
      if (len - pos < 2)
        return DecodeStatus::Incomplete;
      const size_t n = read_u16(data + pos);
      pos += 2;
      out = Value{};
      out.type = Type::Str;
      return read_bytes(n, out.s);
    }
    case 0xDB:
    {
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      const size_t n = read_u32(data + pos);
      pos += 4;
      out = Value{};
      out.type = Type::Str;
      return read_bytes(n, out.s);
    }
    case 0xDC:
    {
      if (len - pos < 2)
        return DecodeStatus::Incomplete;
      const size_t n = read_u16(data + pos);
      pos += 2;
      return read_array(n);
    }
    case 0xDD:
    {
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      const size_t n = read_u32(data + pos);
      pos += 4;
      return read_array(n);
    }
    case 0xDE:
    {
      if (len - pos < 2)
        return DecodeStatus::Incomplete;
      const size_t n = read_u16(data + pos);
      pos += 2;
      return read_map(n);
    }
    case 0xDF:
    {
      if (len - pos < 4)
        return DecodeStatus::Incomplete;
      const size_t n = read_u32(data + pos);
      pos += 4;
      return read_map(n);
    }
    default:
      return DecodeStatus::Error;
    }
  }
} // namespace

void encode(const Value &v, std::vector<uint8_t> &out)
{
  switch (v.type)
  {
  case Type::Nil:
    push_u8(out, 0xC0);
    break;
  case Type::Bool:
    push_u8(out, v.b ? 0xC3 : 0xC2);
    break;
  case Type::Int:
    encode_int(v.i, out);
    break;
  case Type::UInt:
    encode_uint(v.u, out);
    break;
  case Type::Float:
  {
    push_u8(out, 0xCB);
    uint64_t bits = 0;
    std::memcpy(&bits, &v.f, sizeof(bits));
    push_u64(out, bits);
    break;
  }
  case Type::Str:
  {
    const size_t n = v.s.size();
    if (n <= 31)
    {
      push_u8(out, static_cast<uint8_t>(0xA0u | n));
    }
    else if (n <= 0xFFu)
    {
      push_u8(out, 0xD9);
      push_u8(out, static_cast<uint8_t>(n));
    }
    else if (n <= 0xFFFFu)
    {
      push_u8(out, 0xDA);
      push_u16(out, static_cast<uint16_t>(n));
    }
    else
    {
      push_u8(out, 0xDB);
      push_u32(out, static_cast<uint32_t>(n));
    }
    out.insert(out.end(), v.s.begin(), v.s.end());
    break;
  }
  case Type::Bin:
  {
    const size_t n = v.bin.size();
    if (n <= 0xFFu)
    {
      push_u8(out, 0xC4);
      push_u8(out, static_cast<uint8_t>(n));
    }
    else if (n <= 0xFFFFu)
    {
      push_u8(out, 0xC5);
      push_u16(out, static_cast<uint16_t>(n));
    }
    else
    {
      push_u8(out, 0xC6);
      push_u32(out, static_cast<uint32_t>(n));
    }
    out.insert(out.end(), v.bin.begin(), v.bin.end());
    break;
  }
  case Type::Array:
  {
    const size_t n = v.arr.size();
    if (n <= 15)
    {
      push_u8(out, static_cast<uint8_t>(0x90u | n));
    }
    else if (n <= 0xFFFFu)
    {
      push_u8(out, 0xDC);
      push_u16(out, static_cast<uint16_t>(n));
    }
    else
    {
      push_u8(out, 0xDD);
      push_u32(out, static_cast<uint32_t>(n));
    }
    for (const auto &elem : v.arr)
    {
      encode(elem, out);
    }
    break;
  }
  case Type::Map:
  {
    const size_t n = v.map.size();
    if (n <= 15)
    {
      push_u8(out, static_cast<uint8_t>(0x80u | n));
    }
    else if (n <= 0xFFFFu)
    {
      push_u8(out, 0xDE);
      push_u16(out, static_cast<uint16_t>(n));
    }
    else
    {
      push_u8(out, 0xDF);
      push_u32(out, static_cast<uint32_t>(n));
    }
    for (const auto &kv : v.map)
    {
      encode(kv.first, out);
      encode(kv.second, out);
    }
    break;
  }
  case Type::Ext:
  {
    const size_t n = v.bin.size();
    if (n == 1)
      push_u8(out, 0xD4);
    else if (n == 2)
      push_u8(out, 0xD5);
    else if (n == 4)
      push_u8(out, 0xD6);
    else if (n == 8)
      push_u8(out, 0xD7);
    else if (n == 16)
      push_u8(out, 0xD8);
    else if (n <= 0xFFu)
    {
      push_u8(out, 0xC7);
      push_u8(out, static_cast<uint8_t>(n));
    }
    else if (n <= 0xFFFFu)
    {
      push_u8(out, 0xC8);
      push_u16(out, static_cast<uint16_t>(n));
    }
    else
    {
      push_u8(out, 0xC9);
      push_u32(out, static_cast<uint32_t>(n));
    }
    push_u8(out, static_cast<uint8_t>(v.ext_type));
    out.insert(out.end(), v.bin.begin(), v.bin.end());
    break;
  }
  }
}

DecodeStatus decode_one(const uint8_t *data, size_t len, size_t &consumed, Value &out)
{
  size_t pos = 0;
  const DecodeStatus st = decode_impl(data, len, pos, out, 0);
  if (st == DecodeStatus::Ok)
  {
    consumed = pos;
  }
  else
  {
    consumed = 0;
  }
  return st;
}

} // namespace jot_msgpack
