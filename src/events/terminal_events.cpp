// Terminal event dispatch: paste, resize, focus, key, mouse, and terminal-input events.
#include "core/editor.h"
#include "events/keymap_candidates.h"
#include "lua/api/api.h"

void Editor::handle_terminal_event(const Event &ev)
{
  if (ev.type == EVENT_REDRAW)
  {
    return;
  }

  if (ev.type == EVENT_PASTE)
  {
    if (show_floating_terminal && floating_terminal)
    {
      floating_terminal->send_text(ev.paste.text ? ev.paste.text : "");
      needs_redraw = true;
      return;
    }
    IntegratedTerminal *active_terminal = get_integrated_terminal();
    if (show_integrated_terminal && active_terminal && active_terminal->is_focused())
    {
      active_terminal->send_text(ev.paste.text ? ev.paste.text : "");
      needs_redraw = true;
      return;
    }
    // A panel with a text field of its own takes the paste first: with
    // :settings up, the row being edited (or its search bar) is what the user
    // is typing into, and the buffer behind the panel is not.
    if (handle_settings_paste(ev.paste.text ? ev.paste.text : ""))
    {
      return;
    }
    if (lua_api && lua_api->float_paste(ev.paste.text ? ev.paste.text : ""))
    {
      needs_redraw = true;
      return;
    }
    if (show_sidebar && focus_state == FOCUS_SIDEBAR && sidebar_renaming)
    {
      clipboard = ev.paste.text ? ev.paste.text : "";
      sidebar_handle_rename_paste(clipboard);
      needs_redraw = true;
      return;
    }
    cancel_lsp_mouse_hover();
    clipboard = ev.paste.text ? ev.paste.text : "";
    paste_text(clipboard);
    return;
  }

  if (ev.type == EVENT_RESIZE)
  {
    apply_resize(ev.resize.width, ev.resize.height);
    return;
  }

  // Window focus reporting (DECSET 1004): while unfocused the compositor
  // may repaint our surface from a stale buffer (transparency/blur mixes
  // whatever is behind the window into the cached frame), and the
  // cell-diff renderer then skips repainting rows it believes are already
  // correct. Forgetting the last written frame forces every row back out
  // on top of whatever is (or isn't) there - no ESC[2J clear, which races
  // compositor surface teardown and blanks the window instead of fixing
  // it. The repaint is spread over three passes (~50ms apart): kitty with
  // dynamic opacity + Hyprland transparency needs more than one frame for
  // the surface opacity to settle after refocus; a single repaint lands
  // while the surface is still recompositing and the gaps keep the stale
  // background. Focus-out needs no repaint; it only marks state for a
  // future focus-in.
  if (ev.type == EVENT_FOCUS_IN)
  {
    // Window focus is also the Discord presence's idle clock: coming back
    // restores a presence that the idle timeout had cleared.
    discord.note_focus(true, jot_discord::monotonic_ms());
    if (lua_api)
    {
      const std::string fp =
          (current_buffer >= 0 && current_buffer < (int)buffers.size())
              ? buffers[(size_t)current_buffer].filepath
              : "";
      lua_api->fire_autocmd("FocusGained", fp, current_buffer);
    }
    ui->forget_last_frame();
    needs_redraw = true;
    // Second and third repaints after the surface settles: each re-forgets
    // so the full-row pass really re-emits (a plain needs_redraw would be
    // a no-op once the model matches the baseline again). One-shot timers;
    // render() consumes needs_redraw, the timer only re-arms it.
    event_loop_.set_timeout(60,
                            [this]
                            {
                              ui->forget_last_frame();
                              needs_redraw = true;
                            });
    event_loop_.set_timeout(150,
                            [this]
                            {
                              ui->forget_last_frame();
                              needs_redraw = true;
                            });
    return;
  }

  if (ev.type == EVENT_FOCUS_OUT)
  {
    end_active_resize_drag();
    discord.note_focus(false, jot_discord::monotonic_ms());
    if (lua_api)
    {
      const std::string fp =
          (current_buffer >= 0 && current_buffer < (int)buffers.size())
              ? buffers[(size_t)current_buffer].filepath
              : "";
      lua_api->fire_autocmd("FocusLost", fp, current_buffer);
    }
    return;
  }

  if (ev.type == EVENT_KEY)
  {
    handle_terminal_key_event(ev.key);
    return;
  }

  if (ev.type == EVENT_MOUSE)
  {
    handle_terminal_mouse_event(ev.mouse);
    return;
  }
}

void Editor::handle_terminal_mouse_event(const MouseEvent &mouse)
{
  const bool is_motion = mouse.is_motion();
  if (handle_resize_drag_mouse(mouse.x, mouse.y, is_motion, mouse.released))
  {
    needs_redraw = true;
    return;
  }

  // SGR wheel encoding: low two bits are the wheel axis (0 = vertical,
  // 1 = horizontal after masking modifiers), bits 2-4 are Shift/Alt/Ctrl.
  // Strip modifiers and motion before comparing the base button.
  const int button = mouse.button;
  const int wheel_base = mouse.button & ~MouseCode::WheelMask;
  const bool is_wheel = mouse.is_wheel();
  // Horizontal scroll adjusts scroll_x instead: horizontal wheel codes or a
  // modified vertical wheel (the fallback terminals send with no horizontal
  // encoding) -- Shift+wheel and Ctrl+wheel both. Ctrl+wheel used to zoom the
  // text; the zoom is the keyboard's and :textzoom's alone, so the wheel is
  // the sideways scroll it was before that.
  const bool h_modifier = mouse.shift || mouse.ctrl;
  const bool is_h_wheel = wheel_base == MouseCode::WheelLeft || wheel_base == MouseCode::WheelRight
                          || (h_modifier
                              && (wheel_base == MouseCode::WheelUp
                                  || wheel_base == MouseCode::WheelDown));

  // A click outside the helper dismisses it (like Esc).
  if (show_which_key && mouse.pressed && wheel_base != MouseCode::WheelUp
      && wheel_base != MouseCode::WheelDown)
  {
    close_which_key();
  }

  // jot.input.on_mouse: same contract as the key hook, one layer lower than
  // the floats: a click, a wheel notch or a hover that it consumes never
  // reaches the panes, the picker or the editor's own hit tests.
  if (lua_api
      && lua_api->raw_mouse_input(mouse.x,
                                  mouse.y,
                                  button,
                                  mouse.pressed,
                                  mouse.released,
                                  is_motion,
                                  mouse.ctrl,
                                  mouse.shift,
                                  mouse.alt))
  {
    needs_redraw = true;
    return;
  }

  if (lua_api
      && lua_api->float_mouse(mouse.x,
                              mouse.y,
                              button,
                              mouse.pressed,
                              mouse.released,
                              is_motion,
                              mouse.ctrl,
                              mouse.shift,
                              mouse.alt))
  {
    needs_redraw = true;
    return;
  }

  if (telescope.is_active())
  {
    const bool is_telescope_motion = is_motion && !mouse.pressed;
    const bool is_click = mouse.is_primary_press();
    if (handle_telescope_mouse(mouse.x,
                               mouse.y,
                               is_click,
                               wheel_base == MouseCode::WheelUp,
                               wheel_base == MouseCode::WheelDown,
                               is_telescope_motion))
    {
      return;
    }
  }

  if (is_h_wheel && !telescope.is_active() && !show_command_palette && !search.visible())
  {
    const bool left = wheel_base == MouseCode::WheelLeft
                      || (h_modifier && wheel_base == MouseCode::WheelUp);
    const bool right = wheel_base == MouseCode::WheelRight
                       || (h_modifier && wheel_base == MouseCode::WheelDown);
    handle_mouse_input(mouse.x, mouse.y, false, false, false, left, right);
  }
  else if (is_wheel && !telescope.is_active() && !show_command_palette && !search.visible())
  {
    handle_mouse_input(mouse.x,
                       mouse.y,
                       false,
                       wheel_base == MouseCode::WheelUp,
                       wheel_base == MouseCode::WheelDown);
  }
  else
  {
    const int button_code = mouse.button & MouseCode::ButtonMask;
    const bool supported_motion = !is_motion || show_context_menu
                                  || button_code == MouseCode::Primary
                                  || button_code == MouseCode::NoButton;
    if (supported_motion)
    {
      handle_mouse(mouse);
    }
  }
}

void Editor::handle_terminal_key_event(const KeyEvent &key)
{
  keyboard_press_count++;
  // Typing proves the window is focused: it cancels an idle stretch (so a
  // terminal that misreports focus cannot leave the presence cleared) and
  // restores it on the next poll.
  discord.note_focus(true, jot_discord::monotonic_ms());
  cancel_lsp_mouse_hover();
  if (ctrl_hover_active)
  {
    ctrl_hover_active = false;
    ctrl_hover_buffer = -1;
    ctrl_hover_line = -1;
    ctrl_hover_start = -1;
    ctrl_hover_end = -1;
    needs_redraw = true;
  }
  // A key means the pointer is no longer the subject (Ctrl itself is one
  // when it comes up): the terminal link underline goes with the editor's.
  if (terminal_link_hover_active)
  {
    terminal_link_hover_active = false;
    needs_redraw = true;
  }
  // A key can arrive before a delayed mouse release. Preserve the current
  // selection, but prevent that release from restoring an obsolete cursor.
  mouse_selecting = false;
  mouse_drag_started = false;
  int ch = key.key;
  bool is_ctrl = key.ctrl;
  bool is_shift = key.shift;
  bool is_alt = key.alt;
  int original_ch = ch;

  // A live macro records here, ahead of every mode: this is the one point a
  // key passes through before anything can consume it, so a recording holds
  // chords a Lua keymap owns (Alt+D f, Ctrl+W s, the user's own bindings) and
  // not just the keys that reach handle_input. A replay is the same event
  // with macro_replaying set, which the recorder ignores -- otherwise every
  // played key would be appended to the register it came from.
  macro_note_key(ch, is_ctrl, is_shift, is_alt, original_ch);

  // jot.input.on_key: the raw stream, above every mode. A script that asked
  // for the raw stream is asking for the keys the editor would otherwise keep
  // for itself (a modal prompt's y/n, Ctrl+Q, text zoom), so the hook sits
  // here, before the modal branches, and hands back what it does not want by
  // returning false. A hook that consumes everything is a locked keyboard:
  // the script owns letting Esc through.
  if (lua_api && lua_api->raw_key_input(ch, is_ctrl, is_shift, is_alt, original_ch))
  {
    needs_redraw = true;
    return;
  }

  // Modal prompts own their answer keys before editor chrome callbacks (for
  // example the explorer's Lua `y` keymap) can consume them.
  if (show_quit_prompt)
  {
    handle_input(ch, is_ctrl, is_shift, is_alt, original_ch);
    return;
  }

  if (lua_api && lua_api->float_input(ch, is_ctrl, is_shift, is_alt))
  {
    needs_redraw = true;
    return;
  }

  // Text scale for the terminal frontend, claimed before any mode can
  // swallow the chord (the GUI intercepts its Ctrl+= the same way, and for
  // the same reason). Alt is the form that travels everywhere: Ctrl+'=' has
  // no control byte to ride as, so a terminal without an enhanced-keyboard
  // mode never reports it. Ctrl is accepted too for the terminals that do.
  if (!gui_mode && (is_alt || is_ctrl)
      && (ch == '=' || ch == '+' || ch == '-' || ch == '_' || ch == '0'))
  {
    if (ch == '=' || ch == '+')
    {
      tui_text_zoom(1);
    }
    else if (ch == '-' || ch == '_')
    {
      tui_text_zoom(-1);
    }
    else
    {
      tui_text_zoom(0);
    }
    return;
  }

  bool ctrl_q_shortcut =
      (is_ctrl && (ch == 'q' || ch == 'Q' || original_ch == 'q' || original_ch == 'Q'))
      || ch == 17 || original_ch == 17;
  if (ctrl_q_shortcut)
  {
    if (show_command_palette)
    {
      // While the palette is open, Ctrl+Q dismisses it instead of closing
      // a pane or quitting the editor underneath it.
      handle_command_palette(27, is_ctrl, is_shift, is_alt);
      needs_redraw = true;
      return;
    }
    handle_input('q', is_ctrl, is_shift, is_alt, original_ch);
    return;
  }

  bool toggle_terminal_shortcut = (is_ctrl && (ch == '`' || ch == '~' || ch == '\\' || ch == '|'))
                                  || ch == 28 || original_ch == 28 || ch == 30
                                  || original_ch == 30;
  if (toggle_terminal_shortcut)
  {
    if (show_floating_terminal)
    {
      hide_floating_terminal("Floating terminal hidden (Alt+Shift+T brings it back)");
    }
    else
    {
      toggle_integrated_terminal();
    }
    needs_redraw = true;
    return;
  }

  if (is_ctrl && ch >= 1 && ch <= 26)
  {
    ch = ch + 96;
  }

  // Global dock toggles stay active even while the integrated terminal owns
  // focus, but yield to the command palette so Ctrl+J/Ctrl+B navigate it.
  if (!show_command_palette && is_ctrl
      && (ch == 'b' || ch == 'B' || original_ch == 'b' || original_ch == 'B'))
  {
    if (is_alt || is_shift || ch == 'B' || original_ch == 'B')
    {
      toggle_right_panel();
    }
    else
    {
      toggle_sidebar();
    }
    needs_redraw = true;
    return;
  }
  if (!show_command_palette && is_ctrl && !is_alt && !is_shift
      && (ch == 'j' || ch == 'J' || original_ch == 'j' || original_ch == 'J'))
  {
    toggle_bottom_panel();
    needs_redraw = true;
    return;
  }
  if (is_ctrl && is_shift && !is_alt
      && (ch == 'm' || ch == 'M' || original_ch == 'm' || original_ch == 'M'))
  {
    show_problems_panel();
    needs_redraw = true;
    return;
  }

  // The floating terminal owns the keys while its box is up: it is above the
  // dock both on screen and here.
  if (show_floating_terminal)
  {
    handle_floating_terminal_input(ch, is_ctrl, is_shift, is_alt);
    return;
  }

  IntegratedTerminal *active_terminal = get_integrated_terminal();
  if (show_integrated_terminal && active_terminal && active_terminal->is_focused())
  {
    handle_integrated_terminal_input(ch, is_ctrl, is_shift, is_alt);
    return;
  }

  // Bare-modifier synthetic codes (1021 = Ctrl held down, 1022 = Ctrl
  // released) are a Windows-Terminal-only delivery and have no equivalent
  // on POSIX/kitty-protocol terminals, so the hold-Ctrl helper view they
  // drove has been removed. They are inert here on every platform.
  if (ch == 1021 || ch == 1022)
  {
    return;
  }

  if (lua_api && lua_api->route_modal_key(ch, is_ctrl, is_shift, is_alt, true))
  {
    needs_redraw = true;
    return;
  }

  const bool text_overlay_open = show_quick_pick || show_command_palette || search.visible()
                                 || show_minibuffer || show_save_prompt || show_rename_prompt;
  if (text_overlay_open)
  {
    if (show_which_key)
    {
      close_which_key();
    }
    handle_input(ch, is_ctrl, is_shift, is_alt, original_ch);
  }
  else
  {
    const bool plain_ctrl_c =
        (is_ctrl && !is_shift && !is_alt && (ch == 'c' || ch == 'C')) || ch == 3;
    const bool sidebar_allows_leader =
        focus_state == FOCUS_SIDEBAR && !sidebar_renaming
        && ch == ' ' && !is_ctrl && !is_alt && !is_shift;
    const bool right_panel_allows_leader =
        focus_state == FOCUS_RIGHT_PANEL && active_right_panel_tab != RIGHT_PANEL_GIT
        && ch == ' ' && !is_ctrl && !is_alt && !is_shift;
    const bool bottom_panel_allows_leader =
        focus_state == FOCUS_BOTTOM_PANEL && ch == ' ' && !is_ctrl && !is_alt && !is_shift;
    const bool panel_owns_plain_keys =
        focus_state != FOCUS_EDITOR && !sidebar_allows_leader && !right_panel_allows_leader
        && !bottom_panel_allows_leader && !is_ctrl && !is_alt
        && ((ch & KeyCode::FunctionMarker) == 0);
    if (lua_api && show_which_key)
    {
      if (handle_which_key_input(ch, is_ctrl, is_shift, is_alt, original_ch))
      {
        needs_redraw = true;
        return;
      }
    }
    const bool modal_pending =
        mode != EditorMode::Insert && (modal_operator != 0 || modal_textobj_mod != 0 || modal_count > 0);
    if (lua_api && !plain_ctrl_c && !modal_pending && !panel_owns_plain_keys)
    {
      const std::string mode_tag =
          focus_state == FOCUS_EDITOR ? editor_mode_short(mode) : std::string("n");
      auto candidates =
          event_internal::plugin_key_candidates(ch, is_ctrl, is_shift, is_alt, original_ch);
      event_internal::log_keymap_debug(ch, is_ctrl, is_shift, is_alt, original_ch, candidates);
      for (const auto &candidate : candidates)
      {
        if (lua_api->run_plugin_keymap(candidate, mode_tag))
        {
          needs_redraw = true;
          return;
        }
        if (lua_api->plugin_keymap_is_prefix(candidate, mode_tag))
        {
          open_which_key(candidate);
          needs_redraw = true;
          return;
        }
      }
    }
    handle_input(ch, is_ctrl, is_shift, is_alt, original_ch);
  }
  return;
}
