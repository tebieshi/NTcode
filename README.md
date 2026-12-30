# NTcode

Portable, zero-dependency `x86` Win32 (NT 5.0+) AI coding & legacy OS automation harness targeting **Windows 2000 SP4 through Windows 7 SP1**.

Live-verified on **Windows 2000 SP4 (build 2195)** as a single stripped ~3.2 MB `pei-i386` binary linking only 10 stock system DLLs (`0` SSE instructions, ~8.7 MiB RAM working set with the native GUI open).

## Features in 1.9.1

- **Zero-Dependency NT 5.0 Binary:** Cross-compiled with `i686-w64-mingw32` (`-march=pentiumpro`, `-mcrtdll=msvcrt-os` and `-no-pthread` when supported by the toolchain, subsystem `5.0`), enforced by an automated PE import-table gate ([check_win2k_imports.py](scripts/check_win2k_imports.py)).
- **Modern TLS 1.3 & OpenAI-Compatible Streaming:** Embedded `mbedTLS 3.6.3` with embedded system/Mozilla root CAs (128 in official macOS builds; `TLSv1.3 CHACHA20-POLY1305-SHA256`), streaming `/v1/chat/completions` client with `reasoning_content` (and `delta.reasoning` fallback), interleaved reasoning history, opaque reasoning suppression (`/thinking`), `reasoning_effort`, `parallel_tool_calls`, `prompt_cache_key`, `stream_options.include_usage`, `extra_body`, and multimodal `image_url`.
- **24 Built-in JSON Tools:**
  - *Filesystem & Shell:* `fs_read` (UTF-8 text **and** local `.png`/`.bmp`/`.jpg`/`.jpeg` images attached visually), `fs_edit`, `fs_write` (auto-CRLF for Win2K Notepad), `fs_glob`, `fs_grep` (`PCRE2 10.45`), `proc_exec` (Job Object cleanup + auto-shimmed `rg`, `curl`, `jq`, plus `background`, `is_daemon`, and `notify_on_exit` modes).
  - *Background Tasks & Subagents:* `task_list`, `task_output`, `task_stop` (per-task Win2K Job Object, 64 KB ring buffer, `.ntcode\tasks\task_<id>.log`), plus `subagent_spawn` (`research` locked to `audit` mode or `worker` inheriting policy/approval), `subagent_list`, `subagent_output`, `subagent_wait`, and `subagent_stop`. Uses `subagent_provider`/`subagent_model` when configured and enforces global `max_subagents` (`1..4`, default `2`).
  - *OS Admin & Hardening:* `reg_query`, `reg_write` (WoW64-safe on 64-bit OS), `svc_manage` (SCM), `sys_inspect` (services, dynamic `iphlpapi.dll` ports, Toolhelp32 processes, WMI WQL).
  - *Tier 1 COM:* `com_inspect` (`ITypeInfo`/TypeLib/ROT) & `com_eval` (STA `IActiveScript` JScript/VBScript + Win32 modal-dialog watchdog).
  - *Tier 2 Win32 UI:* `win32_ui` (`list_windows`, `tree`, `menus`, `menu_cmd`, `click`, `set_text`, `focus`, `close`, `find_dialogs`).
  - *Tier 3 Accessibility:* `a11y_tree` (dynamic `oleacc.dll` MSAA on Win2K/XP, `CUIAutomation` UIA on Win7+).
  - *Tier 4 Vision & Input:* `screen_capture` (`BitBlt` + `stb_image_write` PNG with base64 attachment, clickable `[View <file>]` link & inline `RichEdit` thumbnails) & `input_send` (`SendInput`), plus a built-in native Win2K **Image Viewer** (`stb_image.h` PNG/BMP/JPEG decoder, Fit/1:1/zoom/pan, `CF_DIB` clipboard copy, Save BMP, Reveal).
- **Safety & Undo:** Transactional `SQLite 3.49.1` SHA-256 content-addressed backup ledger covering both files and Registry mutations (`/undo`), a native **Undo / Mutations Inspector** with unified diffs and selective per-item/per-turn restore, plus Stage-1 `ApprovalPolicy` (`audit` / `confirm` / `yolo` + `--trust-cwd`) and an optional fail-safe **Stage-2 LLM Approval Judge** (`Mode → Stage-2 LLM Approval Judge`, `/judge on|off|status`, hard-danger calls always ask a human).
- **Built-in Legacy Playbooks:** Four toggleable starter playbooks (`win2k-hardening`, `hta-and-scripting`, `sys-diagnostics`, `retro-dev-workflow`) installable in one click via **Capabilities → Skills → Install Built-in Playbooks** or `/skills install [all|<name>] [global]`, paired with an upgraded base operating prompt covering stock Win2K missing binaries, Job Object/GUI launch rules, and **Inspect → Act → Verify**.
- **Remote Hosted MCP Client:** Native Streamable HTTP and legacy HTTP+SSE JSON-RPC 2.0 client built directly on `mbedTLS 3.6.3` + `http_sse.c` + `yyjson` (zero local subprocesses, Node, or Python). Includes 1-click presets for **Microsoft Learn MCP**, **grep.app**, and **You.com Search MCP**, dynamic `mcp_<server>_<tool>` schema merging, and `/mcp` commands.
- **Local Modern-TLS 1.3 Proxy Bridge (Phase 1):** Opt-in loopback-only HTTP→TLS 1.3 gateway (`127.0.0.1:8088`, zero cert-store or Registry touch) via `--tls-proxy [port]`, `--proxy-only [port]`, `/proxy start|stop|status`, **Tools → TLS 1.3 Proxy Bridge**, or **Settings → Agent**. Lets legacy Win2K `.hta`, VBScript `MSXML2.XMLHTTP`, JScript, C/VB6, and `curl` apps call modern HTTPS APIs via `http://127.0.0.1:8088/https://example.com/path` or the `X-NTcode-Target` header.
- **Agent Skills Loader:** Discovers Markdown skills with optional YAML frontmatter (`name`, `description`) from `Documents\NTcode\skills\*.md` and `<cwd>\.ntcode\skills\*.md`, injecting enabled skills into the system prompt (`/skills`, `/skills reload`).
- **Split Capabilities Sidebar (`--gui`):** Draggable horizontal splitter dividing the left sidebar into **Workspace** files and **Capabilities** (`SysTreeView32` with custom 16×16 pixel-art Win2K icons, `TVS_CHECKBOXES`, and full right-click context menus) for **Providers & Models** (*Use for Agent* / *Use for Sub-agent(s)*), **Tools** (per-workspace enable/disable), **MCP Servers**, and **Skills**.
- **Workspace Config Split:** Shareable non-secret `.ntcode\workspace.json` overrides (`model`, `reasoning_effort`, `approval_mode`, `trust_cwd`, `disabled_tools`, `disabled_mcp_servers`, `disabled_skills`, `extra_body`) overlaid cleanly onto global `Documents\NTcode\config.json` without ever reading or saving API keys, `base_url`, `providers`, `mcp_servers`, `timeout_ms`, `mcp_timeout_ms`, or `max_turns`.
- **Session Persistence & Compaction:** SQLite-backed session history with `--resume [id]`, `/sessions`, `/resume <id>`, GUI **File → Sessions / Resume...** picker, blank 0-message session reuse/pruning (no accumulation of empty sessions on reopen), and `/compact` conversation summarization.
- **First-Run Setup Wizard (`--setup`):** Era-authentic Windows 2000 Wizard97 GUI setup (and CLI setup prompt) on first run when no config exists. Pre-fills the default OpenRouter base URL/model (`https://openrouter.ai/api/v1`, `qwen/qwen3-coder`) for manual editing, saves CRLF config to `Documents\NTcode\config.json` (`My Documents\NTcode\config.json` on Win2K/XP via `SHGetSpecialFolderPathW`), optionally copies `ntcode.exe` there, creates a Desktop `NTcode.lnk` shortcut via `IShellLinkW` COM, and adds the folder to your user `PATH` (`HKCU\Environment\Path`).
- **Native Windows 2000 GUI (`--gui`):** Classic `Tahoma 8pt` `COLOR_3DFACE` interface sharing the exact same `NtAgentSession` engine, featuring a lazy-expanding `SysTreeView32` workspace browser with an `Open...` folder switcher (**File → Open Workspace Folder...**), right-click **Reveal in Explorer** & **Open in...** (**Notepad** on files; **cmd** & auto-detected **PowerShell** on folders), draggable etched vertical splitters, a collapsible right-side **Activity Panel** (`View → Activity Panel` / `Ctrl+Shift+T` / double-click status bar) displaying **Subagents** & **Background Tasks** with a modeless live log/transcript viewer, **Markdown-lite `RichEdit20W` transcript** (**bold**, *italic*, tinted inline/fenced code, headings, tables, clean click-to-copy links), **View** theme switcher (**Classic Paper**, **CRT Green**, **CRT Amber**), modeless **`Ctrl+F` / `F3` Find in Transcript**, **`WM_DROPFILES` drag-and-drop** into the prompt box, MSAA-accessible pane labels, `Ctrl+Enter` multiline prompt, deadlock-free worker-thread `Stop` cancellation, modal tool-approval & 3-tab **Settings** dialog (**Connection**, **Agent**, **Appearance**), 4-part status bar with live `BG:` counter, `Shell_NotifyIconW` system tray icon, and embedded retro pixel-art `.ico`.

## Building on macOS & Linux

Requirements: `mingw-w64` (`i686-w64-mingw32`), `cmake`, `make`, `python3`, `curl`, `unzip`, `tar`, `bzip2`.

- **macOS:** `brew install mingw-w64 cmake python3` (`curl`, `unzip`, `tar`, `bzip2` are built in).
- **Debian / Ubuntu:** `sudo apt-get install mingw-w64 cmake make python3 curl unzip tar bzip2 ca-certificates`. Make sure the **`win32`** thread model compiler is selected (e.g., `sudo update-alternatives --set i686-w64-mingw32-gcc /usr/bin/i686-w64-mingw32-gcc-win32` and the matching `g++`) so the output binary does not pull in `libwinpthread-1.dll`.
- Override the MinGW sysroot with `MINGW_SYSROOT=/path/to/i686-w64-mingw32` if auto-detection misses your install.

```sh
make deps        # Fetch pinned C dependencies into third_party/
make ca-bundle   # Generate embedded CA bundle from host root CAs (or $CA_BUNDLE)
make test-host   # Run host unit tests (HTTP/SSE, LLM wire format, SQLite undo, policy)
make build       # Cross-compile build/ntcode.exe
make check       # Verify PE subsystem 5.0 and Win2K SP4 import allowlist
```

## Quickstart Inside Windows 2000 – Windows 7

```bat
ntcode.exe --gui
```

On first run (or anytime with `ntcode.exe --setup --gui` / **File → Run Setup Wizard...**), the setup wizard walks through API endpoint setup, saving global config to `My Documents\NTcode\config.json` (or `Documents\NTcode\config.json` on Vista/Win7), copying `ntcode.exe`, creating a Desktop shortcut, and optionally adding it to your user `PATH`.

Or launch the classic 16-color Win32 Console REPL (or one-shot `-p`, pointing `<host-ip>` at your host bridge IP when running inside a VM):

```bat
ntcode.exe
ntcode.exe --base-url http://<host-ip>:11434/v1 --model qwen3:8b --mode yolo -p "List files here"
```

Pass `--keep-console` alongside `--gui` if you want to keep the launching console window attached.

### CLI Options

| Option | Description |
| :--- | :--- |
| `--gui` | Launch the native Windows 2000 GUI |
| `--setup` | Run the first-time setup wizard (combine with `--gui` for Wizard97 UI) |
| `-p "<prompt>"` | Run a single one-shot prompt and exit |
| `--config <path>` | Explicit config JSON path |
| `--cwd <dir>` | Start directly in the specified workspace directory |
| `--resume [session_id]` | Resume a saved session from `.ntcode\ntcode.db` (default: latest) |
| `--base-url <url>` | OpenAI-compatible API base URL |
| `--api-key <key>` | API key |
| `--model <name>` | Model identifier |
| `--reasoning-effort <lvl>` | Reasoning effort (`low`, `medium`, `high`, `xhigh`) |
| `--mode <audit\|confirm\|yolo>` | Approval policy mode |
| `--yolo` | Auto-approve tool calls (shorthand for `--mode yolo`; `/undo` remains active) |
| `--trust-cwd` | Auto-allow edits inside the current working directory |
| `--plain` | Disable Win32 console colors |
| `--keep-console` | Keep launching console window attached when using `--gui` |
| `--no-verify-tls` | Disable TLS certificate verification |
| `--init-config [path]` | Write a starter `ntcode.json` (default: `./ntcode.json`) |
| `--caps [--json]` | Print detected OS capabilities |
| `--self-test [--tls-host H] [--skip-net]` | Run built-in runtime self-tests |
| `--applet <rg\|curl\|jq> [args...]` | Run a built-in CLI applet |
| `--version` / `--help` | Show version or usage help |

### Configuration & Environment Variables

**Precedence** (highest wins): CLI flags → Environment variables → Workspace overrides (`.ntcode\workspace.json`, non-secret fields only) → Global/legacy config file → Built-in defaults.

Config file discovery order (unless `--config` is passed):
1. `./ntcode.json`
2. `%USERPROFILE%\My Documents\NTcode\config.json` (or `Documents\NTcode\config.json` on Vista/Win7 via `SHGetSpecialFolderPathW`)
3. `<exe-dir>\ntcode.json`
4. `<exe-dir>\config.json`

**Environment variables:**

| Variable | Description |
| :--- | :--- |
| `NTCODE_BASE_URL` | Overrides `base_url` |
| `NTCODE_API_KEY` | Overrides `api_key` |
| `OPENAI_API_KEY` | Fallback API key (used only if `api_key` is still empty and `NTCODE_API_KEY` is unset) |
| `NTCODE_MODEL` | Overrides `model` |
| `NTCODE_REASONING_EFFORT` | Overrides `reasoning_effort` |
| `NTCODE_PROMPT_CACHE_KEY` | Overrides `prompt_cache_key` |
| `NTCODE_MODE` | Overrides `approval_mode` (`audit`, `confirm`, `yolo`) |

**Config JSON keys** (comments and trailing commas allowed): `base_url`, `api_key`, `model`, `reasoning_effort`, `reasoning_history` (`interleaved` / `always` / `drop`), `parallel_tool_calls`, `include_usage`, `prompt_cache_key`, `extra_body`, `max_tokens`, `temperature`, `timeout_ms`, `verify_tls`, `max_turns`, `approval_mode`, `trust_cwd`, `plain_ui`, `db_path`.

### Slash Commands

- `/help` — command reference
- `/cd <dir>` — switch workspace folder (rebinds `.ntcode\ntcode.db`, reloads `.ntcode\workspace.json`, and resets conversation)
- `/sessions` — list recent workspace sessions stored in SQLite
- `/resume [id]` — resume a saved session (default: latest)
- `/compact` — summarize older turns to shrink context window usage
- `/mcp [refresh [name]]` — list or connect/refresh remote hosted MCP servers
- `/skills [reload]` — list or reload workspace/global agent skills
- `/caps` — detected OS capabilities
- `/mode <audit|confirm|yolo>` — switch approval mode
- `/model <name>` — switch model
- `/effort <none|low|medium|high|xhigh>` — set `reasoning_effort`
- `/thinking` — toggle thinking token display
- `/undo` — roll back all file & registry mutations from the last turn via SQLite SHA-256 blobs
- `/usage` — cumulative token & prompt-cache stats
- `/clear` — reset conversation history
- `/quit` — exit

### Built-in CLI Applets (also auto-shimmed onto `PATH` in `proc_exec`)

```bat
ntcode.exe --applet rg [-i] [-g *.c] <pattern> [path]
ntcode.exe --applet curl [-X METHOD] [-H "K: V"] [-d DATA] [-o FILE] [-f] [-s] [-S] [-L] [-i] [-k] <url>
ntcode.exe --applet jq [-r] [-e] [query] [file]
```

*(Note: `curl -L` is accepted as a compatibility no-op; redirects are not followed.)*

## Planned Release Track

- **1.3.0** — GUI power-ups: `RichEdit20W` Markdown styling, CRT Dark theme toggle, `Ctrl+F` find-in-transcript, drag-and-drop files.
- **1.4.0** — Background tasks & subagents + `SQLITE_THREADSAFE=1`.
- **1.5.0** — Local modern TLS 1.3 loopback proxy bridge.
- **1.6.1** — Stage-2 LLM approval judge, built-in legacy playbooks, menu `&` escaping, and `curl` `-A`/`-m` flags.
- **1.7.0** — Built-in native Win2K Image Viewer (`stb_image.h`) + clickable screenshot & Markdown image links.
- **1.7.1** — Inline `IRichEditOle` transcript thumbnails + multimodal `fs_read` image attachment.
- **1.7.2** — Embedded `DejaVu Sans` BMP symbol font + emoji normalization, smart `screen_capture(hwnd)` (`PrintWindow` on XP+ / focus-capture-restore on Win2K), double-click auto-GUI (`--cli` override), and clearer workspace trust labels.
- **1.9.1** — Fixed Settings → Appearance groupbox border overlap (`Transcript & Privacy (Global)`) and upgraded Settings → Agent `Prompt cache key` to an aligned editable dropdown (`auto`, `none`, or custom) with inline hint.
- **1.9.0** — Security audit &amp; hardening: dynamic Win2K+ DPAPI secret encryption (`config.json` + opt-in `encrypt_sessions`), owner-only NTFS ACLs, active secret redaction, `--ephemeral` `:memory:` mode, `/sessions delete|purge|vacuum` + blob GC, untrusted workspace/skills boundaries, path/command/Judge/COM hardening, TLS proxy CORS/SSRF/framing/refcount fixes, DLL/exe path hardening, and IE5/IE6 CHM help cleanup.
- **1.8.1** — Fixed `.chm` `/#WINDOWS` (`HH_WINTYPE`) field offsets/flags, `PMGL`/`PMGI` `free_space` + quickref stride, added strict metadata verification, and isolated Help launch via out-of-process `hh.exe` (with `hhctrl.ocx` fallback).
- **1.8.0** — Embedded Compiled HTML Help (`.chm`) rich help viewer (`F1` / **Help → Help Topics...**, pure-Python ITSF v3 compiler, zero new static DLLs) + prompt & warning polish.
- **1.10.0** — Optional A2A server (`--serve`) + XP SP3 / Windows 7 SP1 matrix polish.

## Third-Party Licenses

See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for licenses and notices of vendored dependencies and embedded CA certificates.
