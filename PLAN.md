# TerminalFlow C99 Rewrite Plan

> **Status: Complete (Phases 0–6 implemented and verified; 10/10 CTest suites passing).**

Porting `/Users/mustafa/Developer/terminal-flow` (Rust / GPUI Kit, ~20.5k LOC) into `/Users/mustafa/.mcode/projects/c-terminal` (C99 / Better-C-UI).

---

## 1. Reality Check: What Already Exists vs. Remaining Gaps

### Already in `c-terminal` (keep & extend)
- **App shell & chrome** (`src/chrome/app_chrome.{h,c}`): CLI flags, action registry (`APP_MAX_ACTIONS`), native macOS menu bar (`src/platform/app_menu_macos.m`), in-window menu bar on Win/Linux, toasts (`cui_toast`), window geometry persistence, OS dark-mode hooks.
- **Settings persistence** (`src/settings/settings.{h,c}`): `yyjson` pretty-printed JSON, atomic writes (`mkstemp` + `rename` / `MoveFileExW`), per-user config paths, keybinding table.
- **Command palette** (`src/chrome/command_palette.c`): `cui_command_palette` + dynamic provider hook (`app_chrome_set_palette_provider`).
- **Settings dialog** (`src/chrome/settings_dialog.c`): Modal `cui_dialog` with Import/Export JSON, Open Folder, Appearance, Keybindings, About/Diagnostics.
- **Updater** (`src/chrome/updater.{h,c}`): Background GitHub Releases check, SemVer compare, macOS `.app` atomic swap & codesign verify, Linux `.tar.gz` self-update, Windows browser fallback.
- **Logging & crash handler** (`src/log/app_log.{h,c}`): Thread-safe rotating file logger + signal/SEH backtraces.
- **Build & smoke tests** (`CMakeLists.txt`, `tests/`): `cui::cui`, `yyjson`, CTest unit tests + `window_smoke` + `run_script_smoke`.

### Already on `Better-C-UI` `main` (`60866c9` — newer than `c-terminal`'s stale `437c279` pin!)
- **Full interactive terminal add-on (`cui::vterm`, `CUI_VTERM=ON`, `include/cui/cui_vterm.h`)**:
  - Real `libvterm` VT100/xterm-256color/truecolor emulator, cross-platform PTY (`forkpty` on POSIX + ConPTY on Windows), reflowable scrollback, live search, char/word/line/block selection & copy, mouse tracking (with Shift bypass), bracketed paste, OSC 8 + URL link detection/click, OSC 52 clipboard, OSC title & visual bell, 10 built-in theme presets + custom `cui_vterm_theme`, custom fonts/cursor styles/blink/line-height, OS file drop, `on_key` intercept.
- **All 5 core terminal input/platform public helpers ALREADY upstream in `include/cui/cui.h`**:
  - `cui_input_text_get` / `cui_input_text_consume`, `cui_scroll_delta` / `cui_scroll_consume`, `cui_clipboard_get` / `cui_clipboard_set`, `cui_set_cursor`, `cui_claim_text_input` (+ `cui_is_focused`, `cui_set_focus`, `CUI_KEY_LEFT_BRACKET`..`CUI_KEY_GRAVE`, `CUI_KEY_INSERT`, `cui_mouse_clicks`, `cui_mouse_released`, `cui_window_focused`, `cui_dropped_files_claim`, `cui_app_open_url`).
- **Fonts**: JetBrains Mono is already default `CUI_FONT_MONO` + lazy OS system font fallback.
- **Code editor**: `cui_code_editor` (37 languages built-in lexical highlighting, line numbers, undo/redo, bracket matching, Find, Find & Replace, Go to Line, `read_only`).
- **Layout & navigation**: `cui_doc_tabs` (close, middle-click, drag-reorder, overflow scroll), `cui_split` (nestable resizable split), `cui_path_bar`, `cui_data_grid` / `cui_tree_table` (virtualized file list), `cui_status_bar`, `cui_toolbar`.
- **Overlays & forms**: `cui_dialog`, `cui_sheet`, `cui_popover`, `cui_context_menu`, `cui_menu`, `cui_command_palette`, `cui_input` (`.password`), `cui_textarea`, `cui_select`, `cui_radio`, `cui_checkbox`, `cui_color_picker`, `cui_progress`, `cui_spinner`, `cui_toast`, `cui_banner`.
- **OS file drops & images**: `cui_dropped_file_count/cui_dropped_file/cui_file_drag_active`, `cui_font_load_file/memory`, `cui_image_load/create` (PNG/JPEG via `stb_image`), 168 Lucide icons (`cui_icons.h`).

### Small Remaining Gaps to Add Upstream to `Better-C-UI` (`cui::vterm` + `cui_app`)
Bumping `c-terminal`'s CMake pin to `Better-C-UI` `main` eliminates building a custom VT100/PTY/renderer from scratch (~3,500 LOC saved). Only these small, targeted additions in `Better-C-UI` are needed for 100% TerminalFlow parity:
1. **OSC 7 CWD tracking** in `cui_vterm`: `on_cwd(void *user, const char *path)` callback + `cui_vterm_cwd(term)` getter (parses `OSC 7 ; file://host/percent-encoded-path` for tab titles, SSH ready detection, SFTP sync, drag-drop upload, relative Download/Edit).
2. **Raw PTY output hook** in `cui_vterm`: `on_output(void *user, const char *data, size_t len)` callback in `cui_vterm_desc` (called on UI thread in `cui_vterm_poll()` for SSH `HostKeyRecovery` and DECSET 2004 bracketed-paste tracking).
3. **PTY process IDs** in `cui_vterm`: `cui_vterm_child_pid(term)` and `cui_vterm_fg_pid(term)` (POSIX `tcgetpgrp`, `-1` on Windows/`no_pty`) for local CWD fallback polling and Unix `Ctrl+D` root-shell protection.
4. **History/screen/reconnect & cursor helpers** in `cui_vterm`:
   - `cui_vterm_get_scrollback_line(term, index)` (for 500-line local session snapshot).
   - `cui_vterm_copy_screen(term)` (for `Cmd+Alt+C` Copy Screen).
   - `cui_vterm_is_mouse_grabbed(term)` (so right-click context menu suppresses itself when a TUI owns mouse).
   - `cui_vterm_restart_keep_screen(term, desc)` (for SSH auto-reconnect preserving scrollback/colors while exiting alt-screen).
   - `float cursor_width` in `cui_vterm_opts` (bar cursor width `1..6px`, default `2.0f`).
5. **`cui_app_current()`** in `cui_app.h` (so `cui_app_run()` callbacks can pass the live `cui_app *` into `cui_vterm_desc.app` for zero-CPU background PTY wakeups while keeping live resize).

### Remaining App-Side Gaps (in `c-terminal`)
1. **No SVG Renderer in Better-C-UI**: Pre-rasterize the 47 SSH `.svg` icons (`assets/ssh-icons/*.svg`) once into 64×64 RGBA PNGs under `resources/ssh-icons/` (loaded lazily via `cui_image_load`).
2. **AES-256-GCM Password Encryption (`enc-v1:...`)**: Compact, self-contained C99 `src/crypto/aead_gcm.{h,c}` (~350 LOC, zero external deps) for 100% compatibility with Rust `settings.json` backups and legacy `credentials.key` migration.

---

## 2. Complete Rust Feature Inventory & C99 Mapping

Every feature from `/Users/mustafa/Developer/terminal-flow` mapped to its C99 implementation:

### A. Startup, Windowing & Chrome
| # | Rust Feature | Source | C99 Implementation Plan |
|---|---|---|---|
| A1 | Self-binary `SSH_ASKPASS` mode (`LOCAL_TERMINAL_ASKPASS=1`) | `main.rs`, `ssh.rs` | First check in `main()` before `app_chrome_init`: if `LOCAL_TERMINAL_ASKPASS=1` and `argv[1]` contains `password`/`passphrase` (case-insensitive), print `LOCAL_TERMINAL_SSH_SECRET` to stdout and exit 0, else exit 1. |
| A2 | `--preview` isolated temp mode | `main.rs` | Extend `app_chrome_init` CLI parsing: `--preview` uses `<tmp>/TerminalFlow-preview`, disables session restore, defaults CWD to home, ignores user data. |
| A3 | Degraded persistence banner | `main.rs`, `workspace.rs` | If `settings.json` or `terminal-session.json` fails parse/validation, launch with defaults, preserve files on disk, disable saving (`store_writable = false`), show `cui_banner(..., CUI_TONE_DANGER)` below top bar. |
| A4 | Window state restore + display-bounds clamp | `main.rs` | Already in `app_chrome` + `platform_*.{m,c}`; ensure min size `640×480`, default `1000×600`, max clamp `4000×2400`, maximized/fullscreen restore, multi-monitor visibility guard. |
| A5 | Custom dark chrome & macOS traffic lights | `main.rs`, `workspace.rs` | Keep `app_chrome` dark/light/system theme support (or default dark matching Rust `#000000` / `#080c12` chrome); top workspace bar with app title/tab count badge, scrollable tab strip, `+` New tab, Folder/SFTP button, Server dropdown menu. |
| A6 | Native macOS menu bar & Quit/Close unsaved-editor guard | `main.rs` | Extend `app_chrome` / `app_menu_macos.m` with File/Edit/View actions matching Rust's menu tree; hook close/quit callbacks to prompt discard if built-in editor is dirty, and flush session snapshot on clean exit. |
| A7 | Reopen / Dock click activation | `main.rs` | Native macOS `applicationShouldHandleReopen:` in `platform_macos.m`. |

### B. Workspace, Tabs & Split Panes
| # | Rust Feature | Source | C99 Implementation Plan |
|---|---|---|---|
| B1 | Flat tab list + stable tab IDs (UUID v4) | `workspace.rs` | `tf_workspace` holding dynamic array of `tf_tab` (`uuid[37]`, `panes[4]`, `pane_count`, `active_pane`, `axis`). |
| B2 | Tab title resolution (`custom_title` > SSH `profile.name` > `"Missing SSH profile"` > `"{dir} — {shell}"`; ignores OSC 2) | `workspace.rs` | Exact helper `tf_tab_title()`; home-relative `~` formatting + basename of `$SHELL`. |
| B3 | Tab status dot (`Connecting`/`Reconnecting`=warning, `Ready`=success, `Closed`=danger) + SSH icon | `workspace.rs` | Custom tab strip or `cui_doc_tabs` extended/rendered with status dot + PNG icon + `12rem` tab width + edge fade indicators. |
| B4 | Tab interactions: click, middle-click close, `×` close, right-click context menu (`Split right`, `Split down`, `Close tab`), drag-and-drop reorder (`Esc` cancel, edge auto-scroll) | `workspace.rs` | Tab strip component in `src/ui/tab_strip.c` supporting middle-click, `cui_context_menu`, drag-to-reorder with live slot preview + `Esc` cancel, horizontal scroll + fade overlays. |
| B5 | Tab switching (`Ctrl+Tab`, `Cmd+Shift+[/]`, `Cmd/Ctrl+1..9`) & closing last tab quits app | `workspace.rs` | Registered `app_chrome` actions + `Cmd/Ctrl+1..9` handler (stops propagation even if index out of bounds). |
| B6 | Split panes: 1–4 equal panes per tab, single axis (`Horizontal`/`Vertical`) locked on first split | `workspace.rs` | `tf_tab.panes[4]` laid out in `cui_row` or `cui_column` with `CUI_GROW(1)`, `1px` border dividers, per-pane header bar (`Focus`, `×`) when `pane_count > 1`, active pane primary highlight border. |
| B7 | Split inheritance (clones SSH profile or local CWD + `font_scale`, clears output/scroll/browser) & 4-pane shortcut safety guard | `workspace.rs` | `tf_workspace_split_pane()`; swallow split shortcuts at 4 panes so `Ctrl+D` never leaks EOF to shell. |
| B8 | Pane cycling (`NextPane`/`PreviousPane`) & `ClosePane` (closes tab if last pane) | `workspace.rs` | Registered actions enabled when `pane_count > 1` (cycling). |

### C. Terminal Emulator & PTY Session (Powered by `cui::vterm`)
| # | Rust Feature | Source | C99 Implementation Plan |
|---|---|---|---|
| C1 | Full VT100/VT220/xterm emulation, 256-color, 24-bit truecolor, bold/italic/underline/strikethrough/reverse/invisible, wide CJK/emoji, combining marks, alt screen, scroll regions, bracketed paste (`?2004h`) | `session.rs`, `main.rs` | Already built into **`cui::vterm`** (`libvterm` + reflowable scrollback ring buffer). Set `scrollback_lines = 3500`. |
| C2 | Cross-platform PTY spawn, login shell (`$SHELL -l` / `powershell.exe`), env vars (`TERM=xterm-256color`, `COLORTERM=truecolor`, `TERM_PROGRAM=local-terminal`, UTF-8 `LANG` fallback) | `session.rs`, `main.rs` | Already built into **`cui::vterm`** (`forkpty` POSIX + ConPTY Windows); pass `TERM_PROGRAM` / `TERM_PROGRAM_VERSION` via `desc.env`. |
| C3 | Non-blocking reader thread + zero-CPU wakeup | `session.rs`, `main.rs` | Already built into **`cui::vterm`** via `desc.app = cui_app_current()`. |
| C4 | CWD tracking: OSC 7 + 250ms OS process fallback (local) | `session.rs`, `main.rs` | Use upstream `cui_vterm` `on_cwd` / `cui_vterm_cwd()` + local fallback via `app_process_cwd(cui_vterm_child_pid(s))` (`proc_pidinfo` macOS / `/proc/<pid>/cwd` Linux) throttled to 250ms. |
| C5 | Unix `Ctrl+D` root-shell protection | `session.rs` | Handle in `cui_vterm_opts.on_key`: when `Ctrl+D` pressed, suppress if `cui_vterm_fg_pid(s) == cui_vterm_child_pid(s)` AND `app_process_exe_name(pid)` is in `{sh,bash,zsh,fish,dash,ksh,ksh93,csh,tcsh,nu,xonsh}`. |
| C6 | Resize (`TIOCSWINSZ`), live palette updates, cursor styles/blink/width, scrollback, mouse reporting (`Shift` bypass), per-pane zoom, Clear (`Cmd+K`), Restart (`Cmd+R`) | `session.rs`, `main.rs` | All handled directly by **`cui::vterm`** (`cui_vterm_opts`, `cui_vterm_theme`, `cui_vterm_clear`, `cui_vterm_restart` / `cui_vterm_restart_keep_screen`). |

### D. Selection, Clipboard, Links, Search & Context Actions
| # | Rust Feature | Source | C99 Implementation Plan |
|---|---|---|---|
| D1 | Stable-row selection (`Character`, double-click `Word`, triple-click `Line`, soft-wrap text join, `Shift+Click`, drag auto-scroll) | `selection.rs`, `main.rs` | Already built into **`cui::vterm`** (`cui_vterm_copy_selection`, `cui_vterm_select_all`, `cui_vterm_clear_selection`, `word_delimiters`). |
| D2 | Copy, Copy Screen (`Cmd+Alt+C`), Select All (`Cmd+A`), Paste (`Cmd+V` / `Shift+Ins` / middle-click, bracketed paste), `Escape` clears selection | `selection.rs`, `main.rs` | Uses `cui_clipboard_{get,set}`, `cui_vterm_paste`, `cui_vterm_copy_selection`, and upstream `cui_vterm_copy_screen`. |
| D3 | Link & file path detection (OSC 8 hyperlinks + heuristic URL & quoted/unquoted path + `:line:col` stripping) + click + `Cmd+Enter` | `links.rs`, `main.rs` | `cui::vterm` handles OSC 8 & URL click (`r.clicked_link`); add `src/term/links.{h,c}` for quoted/unquoted file path & `:line:col` parsing (used for `Cmd+Enter` / selection Edit & Open link). |
| D4 | In-terminal search: floating top-right bar (`↑`/`↓`/`Enter`/`Shift+Enter`/`Esc`), match counter, match highlighting, center-on-match | `search.rs`, `main.rs` | Uses **`cui::vterm`**'s built-in `cui_vterm_search`/`next`/`prev`/`clear` with a floating top-right overlay bar in `src/ui/term_view.c`. |
| D5 | Context menu (disabled when mouse-grabbed): Copy, Paste, Download (SSH), Edit, Open link, Extract archive, Run, Search with Google, Select all, Copy screen, Find…, Clear terminal | `main.rs`, `selection.rs` | `cui_context_menu` gated on `!cui_vterm_is_mouse_grabbed(s)`; `src/term/selection_actions.{h,c}` embeds `archive-extract.sh` & `zstd-extract.ps1`, quoting, `Run`, Google search URL encoder. |
| D6 | External file drag-and-drop onto terminal (local: shell-quoted paste; SSH: SFTP upload to live OSC 7 CWD with status bar progress & cancel) | `main.rs` | Local tabs use `cui::vterm`'s built-in file drop; SSH tabs pass `.no_file_drop = true` and handle `cui_dropped_file*` + `cui_dropped_files_claim` for SFTP upload. |
| D7 | Per-pane auto-hiding status bar (4px bottom hover zone, 4s show timer on message or `Cmd/Ctrl+Shift+B`, persistent during SFTP transfer with progress bar + `%` + Cancel, right-aligned `cols × rows`) | `main.rs` | Overlay bar pinned to bottom of pane in `src/ui/term_view.c` (zero grid resize). |

### E. SSH & SFTP
| # | Rust Feature | Source | C99 Implementation Plan |
|---|---|---|---|
| E1 | SSH profiles (`id`, `name`, `icon`, `host`, `port`, `username`, `authentication`, `private_key`, `remote_directory`, `run_command`, encrypted `password`) + strict validation (no leading `-`, char allowlists, UUID checks) | `storage.rs`, `ssh.rs` | `src/ssh/ssh.{h,c}` + `src/settings/settings.{h,c}` extensions. |
| E2 | Native OpenSSH transport (`ssh -tt`, `StrictHostKeyChecking=accept-new`, `ConnectTimeout=10`, `ServerAliveInterval=5`, `ServerAliveCountMax=2`, `NumberOfPasswordPrompts=1`, `IdentitiesOnly=yes`, `BatchMode=yes`, self-`SSH_ASKPASS`) | `ssh.rs` | Identical CLI argument builder & env setup spawning system `ssh` inside PTY. Zero `libssh2` dependency! |
| E3 | Remote OSC 7 bootstrap (`sh -lc` wrapper for `bash` `PROMPT_COMMAND`, `zsh` temp `ZDOTDIR` + `precmd` hook + `.zlogout` cleanup, `cd`, `run_command`) | `ssh.rs` | Direct port of `remote_command()` in `src/ssh/ssh.c`. |
| E4 | Host key change auto-recovery (`HostKeyRecovery` tail scanner before first OSC 7 -> `ssh-keygen -R` -> single immediate reconnect) | `ssh.rs`, `main.rs` | Direct port in `src/ssh/ssh.c`. |
| E5 | SSH auto-reconnect (5s retry while tab & window active on non-zero exit/error, preserves scrollback & exits alt screen, stays closed on exit 0) | `main.rs`, `workspace.rs` | 250ms reconnect check when active + immediate check on tab/window activation; preserves `libvterm` screen/scrollback across PTY respawn. |
| E6 | 47 SSH server icons | `ssh_icons.rs`, `assets/ssh-icons/` | Pre-rasterized 64×64 PNGs in `resources/ssh-icons/`, indexed by `src/ssh/ssh_icons.{h,c}` with `"linux"` fallback. |
| E7 | Custom SFTP v3 binary client over `ssh -T -s ... sftp` pipes (all packets: `INIT`/`VERSION`, `OPEN`/`CLOSE`/`READ`/`WRITE`/`LSTAT`/`FSETSTAT`/`OPENDIR`/`READDIR`/`REMOVE`/`MKDIR`/`RMDIR`/`REALPATH`/`STAT`/`RENAME`/`EXTENDED posix-rename@openssh.com`, 32 KiB chunks, 1 MiB packet cap, 100k entry cap, depth 64 cap) | `sftp.rs` | Direct C99 port in `src/sftp/sftp_client.{h,c}` using POSIX pipes / Win32 anonymous pipes + watchdog thread (30s request timeout, 5-min idle timeout, 8 KiB stderr capture, read-only single retry, immediate kill on cancel/close). |
| E8 | Safe SFTP ops: `list` (dirs-first case-insensitive sort), `create` (`EXCL`), `rename`, recursive `delete` (`LSTAT` symlink-safe), `read_file`, atomic `save_file` (conflict check + sibling temp + `FSETSTAT` + `posix-rename`), recursive `upload`, staged `download_to` (`.part` + symlink reject), coalesced `TransferProgress` | `sftp.rs` | Implemented in `src/sftp/sftp_client.c`. |
| E9 | SFTP Browser UI panel (right resizable split `15..40rem` when window `>= 900px`, overlay drawer `<= 75%` when narrow; header with icon/`user@host:port`/close; `Up`/path input/`Refresh`/`Upload`/`Actions` dropdown; live filter; virtualized file list with type icons, POSIX perms, binary size, UTC timestamp; single/double-click, keyboard nav, right-click menu, OS file drop upload; New file/folder/Rename/Delete dialogs; progress + Cancel) | `sftp_browser.rs`, `workspace.rs` | `src/ui/sftp_browser.{h,c}` built with `cui_split` (wide) / `cui_sheet` or positioned overlay (narrow), `cui_input`, `cui_data_grid` or `cui_virtual_list`, `cui_context_menu`, `cui_dialog`, `cui_progress`, `cui_dropped_file*`, `cui_app_file_dialog`. |

### F. Built-in File Editor
| # | Rust Feature | Source | C99 Implementation Plan |
|---|---|---|---|
| F1 | Modal full-viewport editor (`FileEditor`) for Local (<= 100 MiB) & Remote SFTP (<= 16 MiB) regular UTF-8 non-binary files | `editor.rs` | `src/ui/file_editor.{h,c}` wrapping Better-C-UI's `cui_code_editor` inside `cui_dialog` (dynamically resized buffer with headroom so edits don't hit fixed-cap refusal). |
| F2 | Syntax highlighting (exact filename + extension map -> 28+ languages), line endings detection (`LF`/`CRLF`/`CR`) & preservation on save | `editor.rs` | Maps filenames/extensions directly to `cui_code_editor`'s 37 built-in languages; normalizes `\r\n`/`\r` on load and re-encodes on save. *(Bonus: `cui_code_editor` also gives Find, Find & Replace, Go to Line, bracket match out of the box.)* |
| F3 | Dirty state tracking (120ms debounced comparison against saved baseline), `Cmd/Ctrl+S` save, byte-for-byte conflict detection, atomic temp-file swap + permission preservation | `editor.rs` | Background load/save thread with atomic local temp swap (`0o600` + copy mode + `fsync` + `rename`) or `sftp_client_save_file()`. |
| F4 | Unsaved-changes discard guard on `Cancel`, `Escape`, window close, `Cmd+Q`, and update restart | `editor.rs`, `main.rs`, `updater.rs` | Inline confirmation footer (`"Discard unsaved changes?"` / `"Keep editing"` / `"Discard"`), hooked into `app_chrome` close/quit/restart gates. |

### G. Settings, Appearance, Dialogs, Command Palette, Storage & Automation
| # | Rust Feature | Source | C99 Implementation Plan |
|---|---|---|---|
| G1 | 12 built-in terminal color schemes (`midnight-blue`, `rose-pine`, `dracula`, `solarized-dark`, `nord`, `gruvbox-dark`, `tokyo-night`, `tomorrow-night`, `catppuccin-mocha`, `one-dark`, `one-light`, `monokai`) | `appearance.rs` | `src/settings/appearance.{h,c}` with exact hex values, alpha, and ANSI 0..15 palettes. |
| G2 | 10 font families (9 bundled = 35 TTFs copied from Rust `assets/fonts/` into `resources/fonts/`, loaded on demand via `cui_font_load_file` + `Menlo` system font), weights `300..700`, sizes `10..32`, line height `1.0..2.0`, cursor style/blink/width (`1..6px`), custom cursor & selection hex colors | `appearance.rs` | On-demand font loader cache in `src/ui/font_cache.{h,c}`; live propagation to all open panes on Save. |
| G3 | Settings dialog (3 tabs: `General`, `Appearance` with live terminal preview + 12 scheme cards + color pickers + Reset, `Quick Commands` table with inline add/edit/delete & `$` cursor marker docs) + Import/Export backup + Open app data folder | `dialogs.rs` | Extend `src/chrome/settings_dialog.c` (keeping `Keybindings` and `About`/Diagnostics tabs from `c-terminal` as clean additions, or aligning exact tab layout). |
| G4 | Add/Edit SSH Server dialog (`SshForm` with 47-icon picker, auth toggle, key browse, masked secret, remote dir, multi-line run command) & Manage SSH Servers dialog (`ServersView` with Connect/Edit/Delete + inline Undo) | `dialogs.rs` | `src/ui/ssh_dialogs.{h,c}` using `cui_dialog`, `cui_input`, `cui_radio`, `cui_textarea`, `cui_popover`, `cui_app_file_dialog`. |
| G5 | Command Palette (`Cmd/Ctrl+P`) with 3 sections: `Quick Commands` (supports `$` cursor placement + bracketed-paste check), `Servers` (icon + `user@host:port`), `Commands` (all 31 workspace/terminal actions with dynamic availability) | `palette.rs` | Wire `app_chrome_set_palette_provider()` in `src/chrome/command_palette.c` to emit Quick Commands + SSH Servers alongside registered terminal/workspace actions; restore focus & defer execution by 1 frame. |
| G6 | Session persistence (`terminal-session.json` v1, 1s debounced dirty save + monotonic revision lock, 500 local lines with live-prompt stripping & control-char sanitization on restore, SSH output cleared, `BrowserSnapshot.width`, `window-state.json`) | `storage.rs`, `workspace.rs`, `main.rs` | `src/settings/session_store.{h,c}` using `yyjson` + atomic write + 16 MiB read limit. |
| G7 | `terminalflow://` URL scheme (`activate`, `new-terminal?cwd=&title=&command=`) + strict validation + Finder helper AppleScript + `Info.plist` URL registration | `automation.rs`, `scripts/finder-helper.applescript` | `src/platform/automation.{h,c}` parser + macOS `NSAppleEventManager` (`kInternetEventClass`/`kAEGetURL`) queue + `CFBundleURLTypes` in `resources/Info.plist.in` + port `finder-helper.applescript`. |
| G8 | macOS Apple Silicon updater (`mzgs/terminal-flow` GitHub releases, SHA-256 verify, codesign + local cert preservation, `renamex_np` atomic swap, restart prompt) | `updater.rs` | `c-terminal` ALREADY has `src/chrome/updater.c` + `platform_macos.m` self-updater! Verify SHA-256 verification, `renamex_np` swap, and unsaved-editor restart guard parity. |

---

## 3. Target Architecture & File Layout

Keep existing `src/{chrome,log,platform,settings}/` structure and add cohesive, minimal C99 libraries in `CMakeLists.txt`:

```text
c-terminal/
├── CMakeLists.txt                     # Add FetchContent(libvterm), new static libs, unit tests, font/icon resources
├── main.c                             # Askpass hook, workspace init, action registration, frame(), shutdown flush
├── resources/
│   ├── Info.plist.in                  # Add CFBundleURLTypes for terminalflow://
│   ├── fonts/                         # 35 bundled TTFs + licenses copied from terminal-flow/assets/fonts/
│   ├── ssh-icons/                     # 47 pre-rasterized 64x64 PNG icons from terminal-flow/assets/ssh-icons/
│   └── scripts/
│       ├── archive-extract.sh         # Embedded via generated header or C string
│       ├── zstd-extract.ps1
│       └── finder-helper.applescript  # macOS Finder companion applet
└── src/
    ├── crypto/
    │   └── aead_gcm.{h,c}             # Portable C99 SHA-256 + AES-256-GCM + Base64 + UUIDv4 + enc-v1 codec
    ├── platform/
    │   ├── platform.h                 # Extend: reveal_path, process cwd/exe, URL queue
    │   ├── platform_macos.m           # NSWorkspace reveal, AppleEvent URL, proc_pidinfo, Dock reopen
    │   ├── platform_win32.c           # ShellExecuteW reveal
    │   ├── platform_x11.c             # xdg-open reveal, /proc/<pid> cwd/exe
    │   ├── automation.{h,c}           # terminalflow:// URL parser & validator
    │   └── app_menu_macos.m           # Extend Edit/View/File menus + unsaved-editor quit guard
    ├── settings/
    │   ├── settings.{h,c}             # Extend app_settings with terminal, appearance, ssh_servers, quick_commands, backup import/export, enc-v1 migration
    │   ├── appearance.{h,c}           # 12 color schemes, 10 font descriptors, cui_vterm_theme builder, hex validation
    │   └── session_store.{h,c}        # terminal-session.json v1 + revision-ordered atomic async writer
    ├── term/
    │   ├── selection_actions.{h,c}    # Archive extract scripts, Run command, Google search URL, path resolution
    │   └── links.{h,c}                # Quoted/unquoted file path + :line:col & URL parser
    ├── ssh/
    │   ├── ssh.{h,c}                  # OpenSSH argv/env builder, askpass(), OSC 7 remote bootstrap, HostKeyRecovery, ssh-keygen -R, quoting
    │   └── ssh_icons.{h,c}            # 47-icon registry + lazy PNG texture cache
    ├── sftp/
    │   └── sftp_client.{h,c}          # SFTP v3 binary protocol over `ssh -T -s ... sftp`, watchdog, atomic save, upload/download, TransferProgress
    ├── ui/
    │   ├── font_cache.{h,c}           # On-demand TTF loader per family+weight
    │   ├── workspace.{h,c}            # Tabs, 1-4 equal split panes, auto-save (1s), SSH auto-reconnect (250ms), URL dispatch
    │   ├── tab_strip.{h,c}            # Top bar: title, count badge, scrollable reorderable tabs, edge fades, toolbar, server menu
    │   ├── term_view.{h,c}            # Thin wrapper around cui_vterm(): context menu, floating Find bar, status bar, SSH drop, Ctrl+D guard
    │   ├── sftp_browser.{h,c}         # Resizable/overlay SFTP side panel, filterable list, CRUD dialogs, drop upload, progress/cancel
    │   ├── file_editor.{h,c}          # Modal code editor wrapping cui_code_editor, local+SFTP async load/save, conflict & discard guard
    │   └── ssh_dialogs.{h,c}          # Add/Edit SSH server form + Manage SSH servers list with Undo
    └── chrome/
        ├── app_chrome.{h,c}           # Wire TerminalFlow actions, dynamic palette, close/quit hooks, --preview
        ├── settings_dialog.c          # General, Appearance (live preview + 12 scheme cards), Quick Commands, Keybindings, About
        └── command_palette.c          # Quick Commands + SSH Servers + Commands sections with focus restore
```

---

## 4. Phased Implementation Plan

Each phase leaves the project compiling cleanly with `cmake --build` and passing `ctest`.

### Phase 0: Upstream `Better-C-UI` (`cui::vterm` + `cui_app`) & Bump Pin
1. Add the 5 small TerminalFlow hooks in `/Users/mustafa/Developer/Better-C-UI` (+ unit tests in `tests/test_vterm.c`):
   - OSC 7 CWD (`on_cwd` callback + `cui_vterm_cwd()`),
   - Raw PTY output observer (`on_output` callback),
   - PTY process queries (`cui_vterm_child_pid()`, `cui_vterm_fg_pid()`),
   - `cui_vterm_get_scrollback_line()`, `cui_vterm_copy_screen()`, `cui_vterm_is_mouse_grabbed()`, `cui_vterm_restart_keep_screen()`, and `opts.cursor_width`,
   - `cui_app_current()` in `cui_app.h`.
2. Bump `c-terminal/CMakeLists.txt` pin to the new `Better-C-UI` commit, enable `CUI_VTERM=ON`, and link `cui::vterm`.

### Phase 1: Foundation — Crypto, Appearance, Settings & Session Store
1. Implement `src/crypto/aead_gcm.{h,c}` (SHA-256, AES-256-GCM, Base64, UUIDv4, `enc-v1` encrypt/decrypt) + unit tests verifying test vectors & Rust `enc-v1` format compatibility.
2. Implement `src/settings/appearance.{h,c}` with all 12 schemes (building `cui_vterm_theme`) and 10 font descriptors; copy the 35 TTFs + licenses into `resources/fonts/` and pre-rasterize the 47 SVG icons into `resources/ssh-icons/*.png`.
3. Extend `src/settings/settings.{h,c}` with `restore_session`, `default_directory`, `font_family`, `font_size`, `appearance`, `ssh_servers[]`, `quick_commands[]`, strict validation, backup Import/Export, legacy `credentials.key` migration, and `--preview` mode.
4. Implement `src/settings/session_store.{h,c}` (`terminal-session.json` v1, clamping, 500-line cap, revision-ordered atomic save).

### Phase 2: Platform Helpers, Terminal View & Workspace Tabs/Splits
1. Extend `src/platform/` (`app_reveal_path`, `app_process_cwd`, `app_process_exe_name`, macOS `terminalflow://` Apple Event listener + `Info.plist.in` URL scheme registration + Dock reopen + `src/platform/automation.{h,c}`).
2. Implement `src/ui/font_cache.{h,c}`, `src/term/selection_actions.{h,c}` (embedded `archive-extract.sh` & `zstd-extract.ps1`, `Run`, Google search), and `src/term/links.{h,c}`.
3. Implement `src/ui/term_view.{h,c}` wrapping `cui_vterm()`:
   - `on_key` intercept (`Ctrl+D` root-shell guard, `Esc`, zoom, `Cmd+Enter`), right-click context menu (suppressed when `cui_vterm_is_mouse_grabbed`), floating top-right Find bar, auto-hiding bottom status bar (`cols × rows` + transfer progress/cancel), SSH external file drop.
4. Implement `src/ui/tab_strip.{h,c}` and `src/ui/workspace.{h,c}`:
   - Scrollable tabs with status dot, SSH icon, tab count badge, middle-click close, right-click menu, drag-reorder (`Esc` cancel + edge auto-scroll), `Cmd/Ctrl+1..9`.
   - 1–4 equal single-axis split panes, pane headers, active border highlight, 4-pane safety guard.
   - 1s dirty session auto-save, startup session restore (with prompt stripping & control-char sanitization), `terminalflow://` URL dispatch.

### Phase 4: SSH & SFTP Backend + SFTP Browser UI
1. Implement `src/ssh/ssh.{h,c}` and `src/ssh/ssh_icons.{h,c}`:
   - `askpass()` startup hook, OpenSSH CLI/env builder, POSIX `sh -lc` OSC 7 bootstrap (`bash`/`zsh`), `HostKeyRecovery` + `ssh-keygen -R`, auto-reconnect (5s while active, screen preservation).
2. Implement `src/sftp/sftp_client.{h,c}`:
   - Complete SFTP v3 binary wire protocol over `ssh -T -s ... sftp` pipes, 30s request + 5-min idle watchdog, stderr capture, read retry, `list`, `create`, `rename`, `delete`, `read_file`, atomic `save_file` with `posix-rename@openssh.com`, recursive `upload`, staged `download_to`, `TransferProgress`.
3. Implement `src/ui/sftp_browser.{h,c}`:
   - Responsive right split (`>= 900px`) / overlay drawer (`< 900px`), width persistence (`15..40rem`), path input, live filter, virtualized file list, context menu, New/Rename/Delete dialogs, Upload/Download pickers, external file drop upload, progress bar + Cancel.
4. Connect SSH terminal drag-drop upload & selection Download to `sftp_client`.

### Phase 5: Built-in File Editor, Dialogs, Command Palette & Settings UI
1. Implement `src/ui/file_editor.{h,c}` wrapping `cui_code_editor`:
   - Local (`<= 100 MiB`) & Remote SFTP (`<= 16 MiB`) async load/save, binary/symlink checks, UTF-8 + `LF`/`CRLF`/`CR` preservation, 120ms debounced dirty check, byte-for-byte conflict detection, atomic save, discard confirmation wired to Close/Quit/Update-Restart.
2. Implement `src/ui/ssh_dialogs.{h,c}` (`SshForm` with 47-icon picker + `ServersView` with Delete/Undo).
3. Update `src/chrome/settings_dialog.c` (General, Appearance with live preview & 12 scheme cards + color pickers + Reset, Quick Commands inline table with `$` marker docs, Backup Import/Export, Open app data folder, plus existing Keybindings & About/Updater).
4. Wire `src/chrome/command_palette.c` to expose Quick Commands (with `$` cursor placement + bracketed-paste check), SSH Servers, and all 31 built-in actions with live enabled state.

### Phase 6: Packaging, Regression Tests & Polish
1. Port all 8 crash/boundary regression tests from `src/crash_tests.rs` into `tests/terminal_tests.c`:
   - Viewport & pointer edge clamping (`±FLT_MAX`, `NaN`, `±inf`), restored scroll offset clamping, scrollback capacity boundaries (`3500 + rows`), resize/clear/alt-screen/closed-output state resets, fragmented UTF-8/invalid bytes/huge CSI params + RIS recovery, selection expiry/clipping, corrupt session JSON safety, chunk-boundary identical rendering.
2. Add unit tests for `aead_gcm` (`enc-v1` round-trip, tamper rejection, legacy migration), `ssh` (quoting, host/user validation, `HostKeyRecovery`, `remote_command`), `sftp_client` (packet codec, path validation, permissions formatting), `links` & `selection` (URLs, paths, `:line:col`, archive commands), `automation` (`terminalflow://` validation), and `appearance` (all 12 schemes).
3. Update `resources/Info.plist.in`, `run.sh`, `install.sh`, `release.sh` (bundle `fonts/`, `ssh-icons/`, Finder helper applet, local signing cert preservation, SHA-256 updater check).
4. Manual interactive QA checklist: local shells (`zsh`/`bash`), TUIs (`vim`, `tmux`, `htop`, `less`), wide CJK/emoji, split panes (1–4, H/V), tab drag-reorder, search, Cmd+click links, SSH password + key + host-key recovery + auto-reconnect, SFTP CRUD + upload/download + cancel, local & remote editor save + conflict + discard guard, Finder helper + `terminalflow://`, resize & dark/light verification.

---

## 5. Verification Strategy

Every phase runs:
```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```
Plus interactive launch via `./run.sh` on macOS for UI/terminal/SSH/SFTP verification.

---

## 6. Open Decisions Before Implementation

1. **`Better-C-UI` Phase 0 Upstream Hooks**:
   - The 5 core input helpers (`cui_input_text_get`, `cui_scroll_delta`, `cui_clipboard_get/set`, `cui_set_cursor`, `cui_claim_text_input`) and `cui::vterm` are **already** on `main` (`60866c9`).
   - Confirm whether to add the 5 `cui::vterm` / `cui_app` hooks listed in Phase 0 (`on_cwd`/`cui_vterm_cwd`, `on_output`, `child_pid`/`fg_pid`, scrollback/screen/mouse-grab/keep-screen-restart/`cursor_width`, `cui_app_current`) to `/Users/mustafa/Developer/Better-C-UI` and bump `c-terminal`'s CMake pin.
2. **Data Directory Compatibility**:
   - Rust stores settings in `~/Library/Application Support/RustTerminal/settings.json`; `c-terminal` currently uses `~/Library/Application Support/TerminalFlow/settings.json`.
   - Keep `TerminalFlow/` (while supporting Import of Rust `settings.json` backups via `enc-v1`), or share `RustTerminal/` directly?
3. **Settings Tabs & Chrome Theme**:
   - Keep `c-terminal`'s existing **Keybindings** & **About/Diagnostics** tabs alongside Rust's **General / Appearance / Quick Commands** tabs (and keep System/Light/Dark app chrome option), or match Rust's exact 3-tab dark-only chrome?
