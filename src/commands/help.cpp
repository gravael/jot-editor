#include "commands/utils.h"
#include "core/editor.h"

#include <vector>

using namespace CommandLineUtils;

void Editor::show_command_help(const std::string &topic_text)
{
  const std::string topic = to_lower_copy(trim_copy(topic_text));
  if (topic == "commands" || topic == "cmd" || topic == "ex")
  {
    // A popup, like the keybind help below: the list is long enough to wrap
    // over several rows, which is what the popup is for. (On the status line it
    // was a message the Lua status handler no longer draws -- the command list
    // has to be read, not glimpsed.)
    const std::string commands =
        "Commands: :w :q :wq :e <file> :find [dir] :mkfile <p> :mkdir <p> "
        ":rename <old> <new> :rm <p> :cpppair <p> :cppimpl [p] "
        ":cppcheck [on|off|next|prev] :rest [name|last] "
        ":line N[:C] :bd :sp "
        "[left|right|up|down] :vsp [left|right] "
        ":splitleft/:splitright/:splitup/:splitdown :bn :bp :home "
        ":resume :recent :openrecent [n] :reopen :autosave [on/off/ms] "
        ":grep <text> :diagnostics :diagnext :diagprev :symbols :outline "
        ":matchbracket :selectword :selectline :bookmark :bookmarknext "
        ":bookmarkprev "
        ":format :trim "
        ":trimblank :upper :lower :sortlines :sortdesc :reverselines "
        ":uniquelines :shufflelines :joinlines :dupe :copypath :copyname "
        ":datetime :stats :replace :replacei :replaceword :replacere "
        ":surround :unsurround :fold :unfold :togglefold :foldall "
        ":unfoldall :incnum :decnum :lspinstall <server> :lspremove <server> :lspstatus "
        ":tsinstall <language> :tsupdate [language] :tsstatus :tsplayground :tsreload "
        ":update [run] :reload :reloadconfig :reloadplugins "
        ":lua <code> :luafile <path> :plugin new <name> "
        ":task [name] :tasknew <name> :taskrerun "
        ":term :termnew :termzoom :termfloat "
        ":textzoom [in|out|reset|1-4] "
        ":debug <program> :debugconfig [name] :debugstop "
        ":debugcontinue :debugnext :debugstep :debugout "
        ":compile [cmd] :make :cnext :cprev :ckill "
        ":isearch :findfile [path] "
        ":macrorecord [a-z] :macrostop :macroplay [a-z] [n] :macrolist "
        ":gitstatus :gitdiff [file] :gitdiffstaged [file] "
        ":gitstage [file] :gitunstage [file] :gitstageall "
        ":gitunstageall :gitcommit <message> :gitlog :gitblame "
        ":gitrefresh :theme <name>"
        ":gitdiffclose"
        ":gitdiffrefresh";
    show_popup(commands, "Command Help");
    return;
  }

  std::vector<std::string> lines = {
      "Jot Modal Keybind Help",
      "",
      "Modes",
      "  Ctrl+C / Esc     Return to Normal mode (default normal mode keybind)",
      "  i / I / a / A    Enter Insert mode (before, line start, after, line end)",
      "  o / O            Open line below / above and enter Insert mode",
      "  v / V            Enter Visual / Visual-Line mode",
      "",
      "Normal Motions",
      "  h / j / k / l    Move left / down / up / right (supports counts: 5j)",
      "  w / W / b / B    Next / previous word or WORD",
      "  e / E            End of word or WORD",
      "  0 / ^ / $        Line start / first non-blank / line end",
      "  gg / G           File start / file end (or line N with count)",
      "  { / } / %        Previous / next paragraph, matching bracket",
      "  f/F/t/T + char   Find / till char on line (; and , repeat)",
      "  Ctrl+D / Ctrl+U  Half-page down / up",
      "  Ctrl+O / Ctrl+I  Jump back / forward in jumplist",
      "  ] / [ + d/f/c/b/e/t  Next / prev diagnostic, function, class, bookmark, compile, TODO",
      "",
      "Normal & Visual Operators",
      "  d / c / y        Delete / change / yank + motion or text object (dd, cc, yy)",
      "  i / a + object   Text objects: w W \" ' ` ( [ { < f c a s",
      "  x / X / s / S    Delete char, change char / line",
      "  D / C / Y        Delete / change / yank to end of line",
      "  r<ch> / ~ / J    Replace char / toggle case / join lines",
      "  p / P            Put (paste) after / before cursor",
      "  u / Ctrl+R       Undo / redo",
      "  > / <            Indent / outdent (>> and << on lines)",
      "  gcc / gc         Toggle comment (line / visual selection)",
      "  q<a-z> / @<a-z>  Record / replay macro (q stops recording)",
      "  m<a-z> / '<a-z>  Set / jump to buffer mark",
      "  za/zc/zo/zm/zr   Fold toggle / close / open / all",
      "  zz / zt / zb     Center / top / bottom cursor in viewport",
      "  : / / / n / N    Ex command / search / next / previous match",
      "  K / gd / gr / gi Hover / definition / references / implementation",
      "",
      "Leader (Space in Normal / Visual)",
      "  Space f          Find: f files, g grep, r recent, p path, i isearch, s/w symbols, t TODO",
      "  Space c          Code: d def, c decl, t typedef, i impl, h header, r refs, n rename, a actions, k hover, f format, o outline",
      "  Space b          Buffer: d close, n new, r reopen, m bookmark, l/h next/prev",
      "  Space w          Window / Pane: s/v split, h/j/k/l focus, c close, o zoom, e equalize, r rotate, x swap",
      "  Space g          Git: g panel, d diff, s status, l log, b blame",
      "  Space x          Diagnostics / Build: x file, w workspace, c compile, k stop, n/p next/prev error",
      "  Space u          UI: e explorer, t theme, m minimap, z zen, u undotree, s settings",
      "  Space t          Terminal: t panel, f float, n new",
      "  Space s          Selection / Surround: e expand, c shrink, m occurrences, u unsurround, w wrap",
      "  Space h          Harpoon: a add, m menu, d drop, c clear, n/p step, 1..9 jump",
      "  Space a          AI: c chat, n new, s send, x stop, i inline rewrite, a actions, h status",
      "",
      "Global Chords",
      "  Ctrl+S / Ctrl+Q  Save / close pane or quit",
      "  Ctrl+P / Ctrl+E  Command palette / file finder",
      "  Ctrl+B / Ctrl+J  Toggle sidebar / bottom panel",
      "  Ctrl+`           Toggle integrated terminal",
      "  Ctrl+W           Pane prefix (h/j/k/l, s/v, c, o, e, r, x)",
      "  Ctrl+Shift+C / V System clipboard copy / paste",
      "  Ctrl+Tab         Cycle pane tabs (Alt+1..9 workspace tabs)",
      "  F5..F11          Debugger controls",
      "",
      "Tips",
      "  :help commands   Show ex-command summary",
      "  :help            Show this keybind help"};

  std::string out;
  for (size_t i = 0; i < lines.size(); i++)
  {
    out += lines[i];
    if (i + 1 < lines.size())
    {
      out.push_back('\n');
    }
  }
  show_popup(out, "Keybind Help");
}
