# TerminalFlow

A native terminal workspace for developers working across local projects and remote servers, built in C99 with [Better-C-UI](https://github.com/mzgs/Better-C-UI) (`cui::cui` + `cui::vterm`) and `libvterm`.

TerminalFlow brings shell sessions, SSH connections, SFTP transfers, and a built-in file editor into one lightweight desktop app. Developers can run commands, inspect output, move files, and edit local or remote code without switching between separate terminal, file-transfer, and editor windows.

![TerminalFlow showcase: split panes, SSH and SFTP, and a built-in editor](assets/terminalflow-showcase.png)

**Split panes · SSH & SFTP · Built-in editor**

## Install

Install or update the latest release on macOS or Linux directly from GitHub Releases (avoids browser `com.apple.quarantine` Gatekeeper warnings for non-notarized macOS builds):

```sh
curl -fsSL https://raw.githubusercontent.com/mzgs/terminal-flow/main/install.sh | sh
```

Pass a specific tag with `sh -s -- v0.1.3`, or override `REPO`, `VERSION`, and `INSTALL_DIR` via environment variables. On macOS this installs into `/Applications` (or `~/Applications` if `/Applications` is not writable); on Linux it installs the binary into `~/.local/bin` along with its `.desktop` entry and icon into `~/.local/share`. Windows archives are available on [GitHub Releases](https://github.com/mzgs/terminal-flow/releases/latest).

## Who it is for

- Developers who build and test locally while deploying or debugging over SSH.
- Engineers and server administrators who need terminal access, remote file management, and quick edits in the same workspace.

## Project status

TerminalFlow is under active development. The repository includes the terminal, SSH/SFTP, editor, and workspace features documented below, with CI release packaging for macOS, Linux, and Windows.

## Features

### Terminal and workspace

- Native terminal rendering with `cui::vterm` (`libvterm`) and a real PTY for each shell.
- Uses your configured shell (`SHELL`) as a login shell on Unix, falling back to `/bin/sh`, or `cmd.exe` on Windows.
- ANSI 256-color and truecolor output, Unicode text, alternate-screen terminal apps, mouse reporting, bracketed paste, and live working-directory tracking (OSC 7 with OS process fallback).
- Multiple tabs with directory or server labels, status indicators (**Connecting**, **Ready**, **Reconnecting**, and **Closed**), middle-click close, and right-click tab actions.
- Drag tabs to reorder them (`Escape` cancels); the tab strip scrolls when tabs overflow.
- Split a tab into up to **four independent panes**, arranged side by side or in rows. New panes inherit the current directory and SSH profile.
- Switch tabs and panes with the keyboard, close individual panes, and restart a stopped shell. Includes 4-pane split shortcut protection and a Unix root-shell `Ctrl+D` guard.
- Reveal the local working directory in the system file manager, or toggle the SFTP panel for an SSH terminal.
- Reflowable scrollback with mouse-wheel, trackpad, draggable scrollbar, and **Shift+PageUp/PageDown/Home/End** navigation.
- Per-pane zoom, reset to actual size, and a temporary status bar for shell and transfer messages.

### Selection, clipboard, and search

- Click once to set a starting point, then **Shift-click** elsewhere to select the text between the two positions. Drag to select text, double-click for a word, triple-click for a line, and **Alt-drag** for block selection.
- Hold **Shift** to select text in terminal apps that capture the mouse.
- Copy selected text, copy the visible screen, select all scrollback, and paste from the clipboard.
- Selection handles Unicode and wrapped lines across scrollback.
- Click hovered OSC 8 hyperlinks or detected URLs to open them in your browser (dragging across a link still selects text).
- Open selected URLs or file paths (including `path:line:column` diagnostics and paths in SSH output) with **⌘Enter / Ctrl+Enter**, **Open selected link or file** in the command palette, or the right-click context menu.
- Case-insensitive literal search across the full terminal history, including wrapped lines, with highlighted results and a match counter.
- Navigate results with **Enter / Shift+Enter** or **⌘G / ⌘⇧G**; close search with **Escape**.
- Clear both the visible terminal and its scrollback.

### Actions on selected text

Select text or a filename in terminal output, then use the right-click context menu or command palette (automatically suppressed when a TUI app captures the mouse):

- **Edit** a local or remote text file; relative paths resolve against the shell's current directory.
- **Download** a selected remote file to a local destination.
- **Extract archive** in the current shell: ZIP, TAR, compressed TAR (`.tar.gz`, `.tar.bz2`, `.tar.xz`, `.tgz`, `.tbz2`, `.txz`, `.targz`), Zstandard (`.zst`, `.tar.zst`, `.tzst`), and standalone Gzip, Bzip2, or XZ files on Unix. Unix ZIP and Zstandard helpers can install a missing tool through a supported package manager; the Windows Zstandard helper can download an official release binary.
- **Run** a selected `.sh` or extensionless script in a Unix shell, making it executable first.
- **Search with Google** opens the selected text as a query in your browser.

### SSH connections

- Add, edit, connect to, and delete named server profiles; undo a profile deletion.
- Configure the host, port, username, optional starting directory, and a server icon from the 47 bundled icons.
- Password authentication, default or agent keys, or a chosen private-key file with an optional saved passphrase (handled via a self-binary `SSH_ASKPASS` hook).
- Saved passwords and passphrases use AES-256-GCM application-key encryption (`enc-v1`) to obscure them in settings. The encryption key is embedded in the app binary.
- Connect from the server manager, workspace menu, or searchable command palette.
- SSH keepalives (`ServerAliveInterval=5`, `ServerAliveCountMax=2`) and automatic reconnect attempts every five seconds while the tab and window are active, preserving scrollback.
- One automatic recovery attempt (`ssh-keygen -R`) for a changed host key during connection startup, with a message in the terminal.

### SFTP file browser and transfers

- Built-in SFTP v3 client over OpenSSH pipes (Unix/macOS) with a resizable right-side panel (`>= 900 px` window width) or overlay drawer (`< 900 px`).
- Editable directory path, parent-folder navigation, and refresh.
- Case-insensitive filename filtering, folders listed first, file-type icons, sizes, and modification times.
- Open folders or edit files with **Enter**, a double-click, or the context menu.
- Create files and folders, rename entries, and delete files or folders with confirmation.
- Upload multiple files or folders, and download files or folders recursively.
- Drag local files or folders into the SFTP panel to upload them. Dropping them into an SSH terminal uploads to the remote shell's reported working directory.
- Dropping files into a local terminal inserts shell-quoted paths.
- Transfer progress with a percentage, current-file status, and cancellation controls.
- Remote folder deletion is recursive; symbolic links are removed without deleting their targets.

### Built-in file editor

- Open a local file with **⌘O / Ctrl+O**, edit a selected terminal path, or open a remote file from SFTP.
- Syntax highlighting selected from the filename for supported programming, configuration, shell, and markup languages.
- File metadata showing byte count, line count, language, line endings, and saved or unsaved state.
- Save with **⌘S / Ctrl+S**, preserving the detected LF, CRLF, or CR line endings and local file permissions.
- Byte-for-byte conflict detection checks whether the original file changed after opening before overwriting it.
- Save through atomic file replacement; remote saving requires the server's SFTP `posix-rename@openssh.com` extension.
- Unsaved-change prompts when closing the editor or quitting the app.
- UTF-8 text files up to **100 MiB locally** or **16 MiB remotely**; binary files and symbolic links are rejected.

### Command palette and quick commands

- **⌘P / Ctrl+P** opens a keyboard-driven palette with fuzzy, case-insensitive matching.
- Search workspace actions, saved quick commands, and SSH servers; server searches also match usernames, hosts, and ports.
- Add, edit, and delete named quick commands in **Settings → Quick Commands**, including multiline commands.
- Run a quick command in the active local or SSH pane.
- Put a **`$` marker** in a quick command to insert it without executing it and position the cursor at the marker. For example, `git commit -m '$'` leaves the cursor between the quotes. Multiline insertion requires a shell with bracketed paste enabled.

### Appearance and settings

- **12 color schemes:** Midnight Blue, Rose Pine, Dracula, Solarized Dark, Nord, Gruvbox Dark, Tokyo Night, Tomorrow Night, Catppuccin Mocha, One Dark, One Light, and Monokai.
- **10 font choices:** JetBrains Mono, Fira Code, Cascadia Code, Hack, Source Code Pro, Inconsolata, IBM Plex Mono, Ubuntu Mono, DejaVu Sans Mono, and Menlo. All except Menlo are bundled.
- Set font size (**10–32 px**), weight (**300–700** in steps of 100), and line height (**1.0–2.0**).
- Bar, block, or underline cursor; configurable blinking and bar width (**1–6 px**).
- Use palette defaults or custom cursor and selection colors, including transparency.
- System, Light, or Dark app theme with selectable accent colors, live appearance previews, and a reset-to-defaults action; saved changes apply to every open pane.
- Customize action shortcuts in **Settings → Keybindings**.
- Set the starting directory for new tabs, toggle session restoration, open the app data folder, and import or export settings as JSON (including appearance, SSH profiles, and quick commands).

### Session restoration

- Automatically save tab order, the active tab, working directories, zoom, scroll positions, SFTP panel width, and window position, size, and maximized state in `terminal-session.json`.
- Restore up to **500 completed lines of local output per tab** and start a fresh shell in the saved directory.
- Restore SSH profile and directory information and reconnect when the tab becomes active.
- Each tab saves its active pane; split layouts and running processes are not restored. SSH output is not saved.
- A `--preview` workspace starts fresh with an isolated temporary settings folder and no personal SSH profiles or quick commands.

### Updates and desktop integration

- **Settings → About → Check for Updates** checks GitHub Releases for a newer version. On macOS and Linux (when installed in a writable directory), it can download, replace the installation in place, and relaunch; unsaved editor changes are guarded before restarting. On Windows, it links to the GitHub release page.
- On macOS, the **`terminalflow://` URL scheme** can activate the app or open a new local tab with an optional working directory, custom title, and startup command:

```sh
open 'terminalflow://activate'
open 'terminalflow://new-terminal?cwd=%2Ftmp&title=Scratch&command=pwd'
```

URL parameters are `cwd`, `title`, and `command`. Percent-encode parameter values; `cwd` must be an existing absolute directory. URL commands run in the newly opened shell.

## Build and run locally

Requires Git, CMake **3.14 or newer**, a C99 compiler, and `libvterm`:

- **macOS:** `brew install libvterm`
- **Debian / Ubuntu:** `sudo apt-get install libx11-dev libvterm-dev`

On macOS, build and launch the app bundle from the repository root:

```sh
./run.sh
```

`run.sh` configures CMake on first run, incrementally rebuilds changed files, bundles fonts and SSH icons into `TerminalFlow.app`, and launches the app.

On any platform, build and run the test suite directly with CMake:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

To launch an isolated preview workspace, pass `--preview` to the built binary (for example `build/TerminalFlow.app/Contents/MacOS/TerminalFlow --preview` on macOS or `./build/terminalflow --preview` on Linux).

### Settings location and CLI flags

Settings and session state are stored in:

- **macOS:** `~/Library/Application Support/TerminalFlow/`
- **Windows:** `%LOCALAPPDATA%\TerminalFlow\`
- **Linux:** `$XDG_CONFIG_HOME/TerminalFlow/` (default `~/.config/TerminalFlow/`)

Supported CLI flags: `--help` (`-h`), `--version` (`-v`), `--settings <path>`, `--preview`, and `--software`.

## GitHub releases

Commit and push your changes first, then run:

```sh
./release.sh --dry-run
./release.sh
```

The script bumps the `VERSION` in `CMakeLists.txt` (or takes an explicit `MAJOR.MINOR.PATCH` argument), optionally syncs macOS signing secrets from `~/.macos-codesign` via `gh`, commits, creates an annotated `vX.Y.Z` tag, and pushes to trigger `.github/workflows/ci.yml`.

When all native builds and tests pass, the workflow publishes a macOS app ZIP, a Linux tarball, and a Windows ZIP to GitHub Releases with generated release notes.

## Keyboard shortcuts

| Action | macOS shortcut |
| --- | --- |
| New tab | ⌘T |
| Next / previous tab | ⌘⇧] / ⌘⇧[ (or ⌃Tab / ⌃⇧Tab) |
| Select tab 1–9 | ⌘1–9 |
| Split right | ⌘D |
| Split down | ⌘⇧D |
| Next / previous pane | ⌘⌥→ / ⌘⌥← |
| Close pane | ⌘⇧W |
| Close tab | ⌘W |
| Command palette | ⌘P |
| Find in terminal | ⌘F |
| Next / previous search result | ⌘G / ⌘⇧G |
| Copy selection | ⌘C |
| Copy visible screen | ⌘⌥C |
| Paste | ⌘V |
| Select all scrollback | ⌘A |
| Open selected link or file | ⌘Enter |
| Clear terminal and scrollback | ⌘K |
| Restart stopped shell / reconnect disconnected SSH | ⌘R |
| Show status bar | ⌘⇧B |
| Settings | ⌘, |
| Manage SSH servers | ⌘⇧S |
| Open local file | ⌘O |
| Save in file editor | ⌘S |
| Zoom in / out / reset | ⌘+ / ⌘− / ⌘0 |
| Toggle fullscreen | ⌘⌃F |
| Quit | ⌘Q |

On macOS, app shortcuts use **⌘**; Ctrl combinations pass through to terminal programs. On Windows and Linux, app shortcuts use **Ctrl** in place of **⌘** (with **F11** for fullscreen, and **Ctrl+Shift+C / Ctrl+Shift+V / Shift+Insert / Ctrl+Shift+A** for terminal copy, paste, and select all). Most action shortcuts can be customized in **Settings → Keybindings**.
