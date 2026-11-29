// The LuaLS stub is what a plugin author sees in the editor, so it has to list
// every callable this build registers. A binding added without a stub line
// disappears from completions and hover without anything failing, which is how
// the file fell behind the API the first time. This test walks the recorded
// surface after init and the checked-in stub, and fails on either difference.
#include "lua/api/api.h"
#include "lua/embedded_lua.h"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

namespace
{
  // The callables and namespaces the stub declares, as dotted names. Namespace
  // fields (`---@field ui jot.api.ui`) are how the nested class is reached, not
  // callables, so only `fun` fields count toward the function set.
  std::set<std::string> stub_callables(const std::string &text)
  {
    std::set<std::string> out;
    std::string ns;
    size_t start = 0;
    while (start < text.size())
    {
      size_t end = text.find('\n', start);
      if (end == std::string::npos)
      {
        end = text.size();
      }
      const std::string line = text.substr(start, end - start);
      start = end + 1;
      const std::string class_prefix = "---@class jot.api";
      if (line.rfind(class_prefix, 0) == 0)
      {
        ns = line.size() > class_prefix.size() ? line.substr(class_prefix.size() + 1) : "";
        continue;
      }
      const std::string field_prefix = "---@field ";
      if (line.rfind(field_prefix, 0) != 0)
      {
        continue;
      }
      const size_t name_end = line.find(' ', field_prefix.size());
      if (name_end == std::string::npos)
      {
        continue;
      }
      const std::string name = line.substr(field_prefix.size(), name_end - field_prefix.size());
      const std::string type = line.substr(name_end + 1);
      if (type.rfind("fun", 0) != 0)
      {
        continue;
      }
      out.insert(ns.empty() ? name : ns + "." + name);
    }
    return out;
  }
} // namespace

TEST_CASE("Every Lua binding has a field in the LuaLS stub")
{
  LuaAPI api(nullptr);
  REQUIRE(api.init());

  size_t size = 0;
  const unsigned char *bytes = jot_embedded::find("luals/jot_api.lua", &size);
  REQUIRE(bytes != nullptr);
  REQUIRE(size > 0);
  const std::string stub(reinterpret_cast<const char *>(bytes), size);

  std::set<std::string> declared = stub_callables(stub);
  std::set<std::string> actual;
  for (const LuaApiEntry &entry : api.api_entries())
  {
    if (entry.callable)
    {
      actual.insert(entry.name);
    }
  }

  std::string missing;
  for (const std::string &name : actual)
  {
    if (declared.count(name) == 0)
    {
      missing += missing.empty() ? name : ", " + name;
    }
  }
  INFO("missing from luals/jot_api.lua: " << missing);
  REQUIRE(missing.empty());

  std::string extra;
  for (const std::string &name : declared)
  {
    if (actual.count(name) == 0)
    {
      extra += extra.empty() ? name : ", " + name;
    }
  }
  INFO("not in this build: " << extra);
  REQUIRE(extra.empty());
}

TEST_CASE("The LuaLS stub covers every namespace")
{
  LuaAPI api(nullptr);
  REQUIRE(api.init());

  size_t size = 0;
  const unsigned char *bytes = jot_embedded::find("luals/jot_api.lua", &size);
  REQUIRE(bytes != nullptr);
  const std::string stub(reinterpret_cast<const char *>(bytes), size);

  std::set<std::string> declared;
  size_t start = 0;
  while (start < stub.size())
  {
    size_t end = stub.find('\n', start);
    if (end == std::string::npos)
    {
      end = stub.size();
    }
    const std::string line = stub.substr(start, end - start);
    start = end + 1;
    const std::string prefix = "---@class jot.api";
    if (line.rfind(prefix, 0) == 0 && line.size() > prefix.size())
    {
      declared.insert(line.substr(prefix.size() + 1));
    }
  }

  std::string missing;
  for (const LuaApiEntry &entry : api.api_entries())
  {
    if (!entry.callable && declared.count(entry.name) == 0)
    {
      missing += missing.empty() ? entry.name : ", " + entry.name;
    }
  }
  INFO("namespaces without a stub class: " << missing);
  REQUIRE(missing.empty());
}
