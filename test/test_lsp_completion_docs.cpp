// Documentation for the selected completion row: the resolve request, the
// markdown it answers with, and the block the popup grows to hold it. The item
// has to go back with its opaque `data`, or the server cannot identify it.
#include "core/editor.h"
#include "lsp/client.h"
#include "lsp/completion_docs.h"
#include "lsp/internal.h"
#include "ui/ui.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace
{
  void seed_config_home()
  {
    char home[] = "/tmp/jot_completion_docs_XXXXXX";
    mkdtemp(home);
    setenv("JOT_CONFIG_HOME", home, 1);
    setenv("JOT_CACHE_HOME", home, 1);
  }

  // The id the client gave the request; the answer must come back on it.
  std::string request_id_from(const std::string &wire)
  {
    const std::string key = "\"id\":";
    const size_t at = wire.find(key);
    if (at == std::string::npos)
    {
      return "";
    }
    const size_t begin = at + key.size();
    const size_t end = wire.find_first_of(",}", begin);
    return wire.substr(begin, end - begin);
  }

  std::string screen_text(Editor &e)
  {
    std::string text;
    UI *ui = e.ui_for_test();
    for (int y = 0; y < ui->get_height(); y++)
    {
      for (int x = 0; x < ui->get_width(); x++)
      {
        const UICell *cell = ui->cell_at(x, y);
        if (cell)
        {
          text += cell->ch;
        }
      }
      text += "\n";
    }
    return text;
  }

  // A file opened with the caret at line:col, so the popup filters the word
  // before the caret.
  std::string open_with_caret(Editor &e, const std::string &text, int line, int col)
  {
    const std::string path = "/tmp/jot_completion_docs_" + std::to_string(::getpid()) + ".cpp";
    std::ofstream out(path);
    out << text;
    out.close();
    e.load_file(path);
    e.apply_resize_for_test(110, 30);
    e.scroll_cursor_to_for_test(line, col);
    return path;
  }

  LSPCompletionItem printf_item()
  {
    LSPCompletionItem item;
    item.label = "printf";
    item.insert_text = "printf";
    item.filter_text = "printf";
    item.kind = 3;
    item.raw_json = "{\"label\":\"printf\",\"kind\":3,\"data\":{\"file\":\"main.cpp\"}}";
    return item;
  }
} // namespace

TEST_CASE("Completion resolve sends the item back with its data", "[jot][lsp]")
{
  LSPClient client("cpp", "/tmp/jot_lsp_resolve", {}, {}, "");
  client.capture_wire_for_test();

  const std::string item = printf_item().raw_json;
  const std::string token = std::string("printf") + '\x1f' + '\x1f' + "printf";
  REQUIRE(client.request_completion_resolve(item, token));
  REQUIRE(client.captured_wire_for_test().size() == 1);
  const std::string &wire = client.captured_wire_for_test().front();
  REQUIRE(wire.find("\"method\":\"completionItem/resolve\"") != std::string::npos);
  // The opaque data field is what the server keys on, and it is still there.
  REQUIRE(wire.find("\"data\":{\"file\":\"main.cpp\"}") != std::string::npos);

  const std::string id = request_id_from(wire);
  REQUIRE_FALSE(id.empty());
  client.receive_for_test(
      "{\"jsonrpc\":\"2.0\",\"id\":" + id
      + ",\"result\":{\"label\":\"printf\",\"detail\":\"int printf(const char *, ...)\","
        "\"documentation\":{\"kind\":\"markdown\",\"value\":\"Writes **text** to stdout.\"}}}");

  auto resolved = client.consume_completion_resolves();
  REQUIRE(resolved.size() == 1);
  REQUIRE(resolved[0].first == token);
  REQUIRE(resolved[0].second.detail == "int printf(const char *, ...)");
  REQUIRE(resolved[0].second.documentation == "Writes **text** to stdout.");
}

TEST_CASE("A resolve that answers nothing still answers", "[jot][lsp]")
{
  LSPClient client("cpp", "/tmp/jot_lsp_resolve_empty", {}, {}, "");
  client.capture_wire_for_test();
  REQUIRE(client.request_completion_resolve(printf_item().raw_json, "tok"));
  const std::string id = request_id_from(client.captured_wire_for_test().front());
  client.receive_for_test("{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"result\":null}");

  auto resolved = client.consume_completion_resolves();
  // The editor caches the row as answered even with nothing to show.
  REQUIRE(resolved.size() == 1);
  REQUIRE(resolved[0].first == "tok");
  REQUIRE(resolved[0].second.documentation.empty());
}

TEST_CASE("A parsed completion item keeps its server object", "[jot][lsp]")
{
  size_t pos = 0;
  lsp_detail::JsonValue value;
  REQUIRE(lsp_detail::parse_json_value(
      "{\"label\":\"add\",\"kind\":3,\"data\":{\"exportName\":\"add\",\"line\":7}}", pos, value));
  const LSPCompletionItem item = lsp_detail::completion_item_from_json(value);
  REQUIRE(item.label == "add");
  REQUIRE(item.raw_json.find("\"data\":{\"exportName\":\"add\",\"line\":7}") != std::string::npos);
}

TEST_CASE("Completion docs reduce markdown to terminal lines", "[jot][lsp]")
{
  const std::vector<std::string> lines = lsp_completion_doc_lines(
      "### Heading\n"
      "\n"
      "- **bold** and `code`\n"
      "\n"
      "See [the docs](https://example.com/x).\n"
      "\n"
      "```cpp\n"
      "int x = 1;\n"
      "```\n",
      40);
  REQUIRE(lines.size() == 7);
  REQUIRE(lines[0] == "Heading");
  REQUIRE(lines[1].empty());
  REQUIRE(lines[2] == "- bold and code");
  REQUIRE(lines[3].empty());
  REQUIRE(lines[4] == "See the docs.");
  REQUIRE(lines[5].empty());
  REQUIRE(lines[6] == "int x = 1;");

  const std::vector<std::string> wrapped =
      lsp_completion_doc_lines("alpha beta gamma delta", 12);
  REQUIRE(wrapped == std::vector<std::string>{"alpha beta", "gamma delta"});
}

TEST_CASE("The resolved docs grow the popup under its list", "[jot][lsp][completion]")
{
  seed_config_home();
  Editor e;
  e.set_home_menu_visible(false);
  open_with_caret(e, "int main()\n{\n  pri\n}\n", 2, 5);

  REQUIRE(e.seed_lsp_completion_for_test({printf_item()}));
  e.render_for_test();
  const int base_h = e.lsp_completion_box_h_for_test();
  REQUIRE(base_h > 0);

  // Painting again does not push the wait out, or it would never come due.
  const std::string identity = e.lsp_completion_docs_identity_for_test();
  REQUIRE_FALSE(identity.empty());
  const long long deadline = e.lsp_completion_docs_deadline_for_test();
  REQUIRE(deadline > 0);
  e.render_for_test();
  REQUIRE(e.lsp_completion_docs_deadline_for_test() == deadline);

  e.age_lsp_completion_docs_hold_for_test(1000);
  REQUIRE(e.lsp_completion_docs_due_for_test());
  REQUIRE_FALSE(e.lsp_completion_docs_due_for_test());

  LSPCompletionItem resolved;
  resolved.detail = "int printf(const char *format, ...)";
  resolved.documentation = "Writes **formatted** output to stdout.";
  e.apply_lsp_completion_resolve_for_test(identity, resolved);
  e.render_for_test();
  REQUIRE(e.lsp_completion_box_h_for_test() > base_h);
  const std::string screen = screen_text(e);
  REQUIRE(screen.find("int printf(const char") != std::string::npos);
  REQUIRE(screen.find("Writes formatted output") != std::string::npos);

  // The setting takes the block away without touching the list.
  e.config_set_for_test("lsp_completion_docs", "false");
  e.request_redraw_for_test();
  e.render_for_test();
  REQUIRE(e.lsp_completion_box_h_for_test() == base_h);
  REQUIRE(screen_text(e).find("Writes formatted output") == std::string::npos);
}

TEST_CASE("With docs off the row is never asked about", "[jot][lsp][completion]")
{
  seed_config_home();
  Editor e;
  e.set_home_menu_visible(false);
  e.config_set_for_test("lsp_completion_docs", "false");
  open_with_caret(e, "int main()\n{\n  pri\n}\n", 2, 5);
  REQUIRE(e.seed_lsp_completion_for_test({printf_item()}));
  REQUIRE(e.lsp_completion_docs_deadline_for_test() == 0);
  REQUIRE(e.lsp_completion_docs_identity_for_test().empty());
}

TEST_CASE("The native painter draws the docs too", "[jot][lsp][completion]")
{
  seed_config_home();
  Editor e;
  e.set_home_menu_visible(false);
  open_with_caret(e, "int main()\n{\n  pri\n}\n", 2, 5);

  LSPCompletionItem item = printf_item();
  item.detail = "int printf(const char *format, ...)";
  item.documentation = "Writes **formatted** output to stdout.";
  REQUIRE(e.seed_lsp_completion_for_test({item}));
  // Without the Lua kit the native fallback paints the same block.
  e.clear_lua_ui_handler_for_test("lsp_completion");
  e.request_redraw_for_test();
  e.render_for_test();

  const std::string screen = screen_text(e);
  REQUIRE(screen.find("int printf(const char") != std::string::npos);
  REQUIRE(screen.find("Writes formatted output") != std::string::npos);
}
