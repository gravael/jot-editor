#ifndef JOT_BASE_MSGPACK_H
#define JOT_BASE_MSGPACK_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace jot_msgpack
{

enum class Type
{
  Nil,
  Bool,
  Int,
  UInt,
  Float,
  Str,
  Bin,
  Array,
  Map,
  Ext,
};

struct Value
{
  Type type = Type::Nil;
  bool b = false;
  int64_t i = 0;
  uint64_t u = 0;
  double f = 0.0;
  std::string s;
  std::vector<uint8_t> bin;
  std::vector<Value> arr;
  std::vector<std::pair<Value, Value>> map;
  int8_t ext_type = 0;

  static Value nil() { return Value{}; }
  static Value boolean(bool v)
  {
    Value out;
    out.type = Type::Bool;
    out.b = v;
    return out;
  }
  static Value integer(int64_t v)
  {
    Value out;
    out.type = Type::Int;
    out.i = v;
    return out;
  }
  static Value uinteger(uint64_t v)
  {
    Value out;
    out.type = Type::UInt;
    out.u = v;
    return out;
  }
  static Value floating(double v)
  {
    Value out;
    out.type = Type::Float;
    out.f = v;
    return out;
  }
  static Value str(std::string v)
  {
    Value out;
    out.type = Type::Str;
    out.s = std::move(v);
    return out;
  }
  static Value binary(std::vector<uint8_t> v)
  {
    Value out;
    out.type = Type::Bin;
    out.bin = std::move(v);
    return out;
  }
  static Value array(std::vector<Value> v = {})
  {
    Value out;
    out.type = Type::Array;
    out.arr = std::move(v);
    return out;
  }
  static Value object(std::vector<std::pair<Value, Value>> v = {})
  {
    Value out;
    out.type = Type::Map;
    out.map = std::move(v);
    return out;
  }

  bool is_nil() const { return type == Type::Nil; }
  bool is_bool() const { return type == Type::Bool; }
  bool is_int() const { return type == Type::Int || type == Type::UInt; }
  bool is_number() const { return is_int() || type == Type::Float; }
  bool is_str() const { return type == Type::Str; }
  bool is_bin() const { return type == Type::Bin; }
  bool is_array() const { return type == Type::Array; }
  bool is_map() const { return type == Type::Map; }

  int64_t as_int(int64_t fallback = 0) const
  {
    if (type == Type::Int)
      return i;
    if (type == Type::UInt)
      return static_cast<int64_t>(u);
    if (type == Type::Float)
      return static_cast<int64_t>(f);
    return fallback;
  }

  uint64_t as_uint(uint64_t fallback = 0) const
  {
    if (type == Type::UInt)
      return u;
    if (type == Type::Int && i >= 0)
      return static_cast<uint64_t>(i);
    return fallback;
  }

  double as_double(double fallback = 0.0) const
  {
    if (type == Type::Float)
      return f;
    if (type == Type::Int)
      return static_cast<double>(i);
    if (type == Type::UInt)
      return static_cast<double>(u);
    return fallback;
  }

  bool as_bool(bool fallback = false) const
  {
    if (type == Type::Bool)
      return b;
    if (is_int())
      return as_int() != 0;
    return fallback;
  }

  std::string as_str(const std::string &fallback = "") const
  {
    if (type == Type::Str)
      return s;
    if (type == Type::Bin)
      return std::string(reinterpret_cast<const char *>(bin.data()), bin.size());
    return fallback;
  }

  const Value *map_get(const std::string &key) const
  {
    if (type != Type::Map)
      return nullptr;
    for (const auto &kv : map)
    {
      if (kv.first.type == Type::Str && kv.first.s == key)
        return &kv.second;
    }
    return nullptr;
  }

  void map_set(const std::string &key, Value val)
  {
    if (type != Type::Map)
      type = Type::Map;
    map.emplace_back(Value::str(key), std::move(val));
  }
};

enum class DecodeStatus
{
  Ok,
  Incomplete,
  Error,
};

// Encodes `v` in canonical compact MessagePack form, appending to `out`.
void encode(const Value &v, std::vector<uint8_t> &out);

// Streaming decoder: reads one complete MessagePack value from `data[0..len)`.
// On Ok, sets `consumed` and `out`. On Incomplete, leaves `consumed = 0`.
DecodeStatus decode_one(const uint8_t *data, size_t len, size_t &consumed, Value &out);

} // namespace jot_msgpack

#endif
