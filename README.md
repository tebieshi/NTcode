<h1>
  <img src="docs/assets/ntcode-icon.png" width="44" height="44" align="absmiddle" alt="NTcode icon" />
  NTcode
</h1>

Portable, zero-dependency `x86` Win32 (NT 5.0+) AI coding &amp; legacy OS automation harness targeting **Windows 2000 SP4 through Windows 7 SP1**.

Live-verified on **Windows 2000 SP4 (build 2195)** and **Windows XP SP3 (build 2600)** — single stripped ~4.5 MB `pei-i386` binary linking only 10 stock system DLLs (`0` SSE instructions).

## Screenshots

| **Windows 2000 SP4 — `you.com` MCP, Wayback CNN.com & Inline Preview** | **Windows XP SP3 — CRT Amber, Subagents, Background Tasks & Tray Balloon** |
| :---: | :---: |
| [![NTcode transcript showing you.com MCP and CNN preview thumbnail](docs/assets/shot-win2k-cnn-ntcode.png)](docs/assets/shot-win2k-cnn-ntcode.png) | [![Windows XP SP3 CRT Amber with Subagents, Background Tasks panel, piped rg, and tray balloon](docs/assets/shot-xp-crt-tasks-balloon.jpg)](docs/assets/shot-xp-crt-tasks-balloon.jpg) |
| **Windows XP SP3 — Live Calculator Automation, Inline Thumbnail & Turn Balloon** | **Windows 2000 SP4 — Wayback 2001 Google™ GIF in Native Image Viewer** |
| [![Windows XP SP3 live Calculator automation with deduped inline thumbnail and turn complete balloon](docs/assets/shot-xp-calc-automation.jpg)](docs/assets/shot-xp-calc-automation.jpg) | [![2001 Google GIF in NTcode built-in Win2K Image Viewer](docs/assets/shot-win2k-google-gif.png)](docs/assets/shot-win2k-google-gif.png) |

## Key Features

- **Zero-Dependency NT 5.0 Single Binary:** Cross-compiled with `i686-w64-mingw32` (`-march=pentiumpro`, `0` SSE instructions, PE subsystem `5.0`, `-mcrtdll=msvcrt-os` and `-no-pthread` when supported by the toolchain) and enforced by an automated PE import-table gate ([check_win2k_imports.py](scripts/check_win2k_imports.py)). Links only 10 stock Win2K system DLLs — no C++ redistributables, Node, or Python required.
- **Native Windows 2000 GUI & Console REPL:** Era-authentic `Tahoma 8pt` Win32 interface (`--gui` or Explorer double-click) and 16-color Console REPL (`--cli`) sharing one `NtAgentSession` engine. Features a split **Workspace** / **Capabilities** sidebar (Providers & Models, Tools, MCP Servers, Skills), Markdown-lite `RichEdit` transcript with **Classic Paper**, **CRT Green**, and **CRT Amber** themes, embedded `DejaVu Sans` BMP symbol fallback, built-in native Image Viewer + inline transcript thumbnails, collapsible **Background Tasks & Subagents** Activity Panel, Win2K-native tray balloon notifications / alert sounds / taskbar flash (**Settings → Notifications**), `Ctrl+F` Find, `Ctrl+scroll` / `Ctrl+0` transcript zoom, drag-and-drop, First-Run Setup Wizard (`--setup`), and embedded `.chm` Help (`F1`).
- **Modern TLS 1.3 & Loopback TLS Proxy Bridge:** Embedded `mbedTLS 3.6.8` with bundled root CAs for streaming OpenAI-compatible `/v1/chat/completions` (reasoning streams, tool calls, prompt caching, multimodal `image_url`), plus an opt-in loopback-only HTTP→TLS 1.3 gateway (`127.0.0.1:8088`, `--tls-proxy` / `--proxy-only`) so legacy `.hta`, VBScript/JScript, and `curl` apps can call modern HTTPS APIs without modifying system certificates or the Registry.
- **28 Built-in Tools & 4-Tier Legacy Windows Automation:** Filesystem (`fs_read` for UTF-8 text and local images, `fs_edit`, `fs_write`, `fs_glob`, `PCRE2` `fs_grep`), Job Object shell (`proc_exec` with auto-shimmed `rg`, streaming `curl`, `jq`, `sha256sum`, `sha1sum`, `md5sum`, `unzip`), background tasks & `research`/`worker` subagents, `tls_proxy` loopback bridge control, cross-thread memory (`memory_search`, `memory_save`, `memory_forget`), Registry/SCM/WMI administration, plus 4-tier GUI automation: COM (`ITypeInfo`/`IActiveScript`), Win32 UI (`HWND`/menus/dialogs), Accessibility (MSAA/UIA), and Vision/Input (`screen_capture` + `SendInput`).
- **Cross-Thread Memory & Hybrid Workspace Search:** Offline `SQLite FTS5` (BM25) + optional hybrid `int8`-quantized vector search (Reciprocal Rank Fusion) across past session summaries, human-readable Markdown notes (`.ntcode\memory\*.md` and global `Documents\NTcode\memory\*.md`), and workspace files. Supports two opt-in embedding backends: OpenAI-compatible `/v1/embeddings` endpoints or air-gapped offline Model2Vec/Potion `NTE1` `.bin` lookup tables (`Documents\NTcode\models\`, built via `scripts/convert_model2vec.py`). Honors `--ephemeral` (never indexes), active secret redaction, and `encrypt_sessions` DPAPI boundaries (keeps DPAPI-encrypted transcripts out of plaintext FTS5).
- **Remote Hosted MCP, Skills & Starter Playbooks:** Native Streamable HTTP and HTTP+SSE JSON-RPC 2.0 MCP client (1-click presets for **Microsoft Learn MCP**, **grep.app**, and **You.com Search MCP**), workspace/global Markdown agent skills, and 6 built-in legacy Windows playbooks (`win2k-hardening`, `hta-and-scripting`, `sys-diagnostics`, `retro-dev-workflow`, `wayback-archive`, `retro-web-dev`).
- **Defense-in-Depth Safety, Undo & Secret Hardening:** Transactional `SQLite 3.49.1` SHA-256 backup ledger (`/undo` + visual diff/restore inspector for files and Registry), `audit` / `confirm` / `yolo` modes + optional Stage-2 LLM Approval Judge, dynamic Win2K+ DPAPI secret encryption (`config.json` + opt-in encrypted SQLite session history), owner-only NTFS ACLs, active secret redaction, `--ephemeral` in-memory mode, and untrusted workspace config isolation.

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

Double-click `ntcode.exe` in Explorer (or run `ntcode.exe --gui`) to launch the native GUI. On first run (or anytime with `ntcode.exe --setup --gui` / **File → Run Setup Wizard...**), the setup wizard walks through API endpoint setup, saving global config to `My Documents\NTcode\config.json` (or `Documents\NTcode\config.json` on Vista/Win7), copying `ntcode.exe`, creating a Desktop shortcut, and optionally adding it to your user `PATH`.

Or launch the classic 16-color Win32 Console REPL (or one-shot `-p`, pointing `<host-ip>` at your host bridge IP when running inside a VM):

```bat
ntcode.exe --cli
ntcode.exe --base-url http://<host-ip>:11434/v1 --model qwen3:8b --mode yolo -p "List files here"
```

Pass `--keep-console` alongside `--gui` if you want to keep the launching console window attached.

### CLI Options

| Option | Description |
| :--- | :--- |
| `--gui` | Launch the native Windows 2000 GUI |
| `--cli` | Force Console REPL mode (skip auto-GUI on Explorer double-click) |
| `--setup` | Run the first-time setup wizard (combine with `--gui` for Wizard97 UI) |
| `-p "<prompt>"` | Run a single one-shot prompt and exit |
| `--config <path>` | Explicit config JSON path |
| `--cwd <dir>` | Start directly in the specified workspace directory |
| `--resume [session_id]` | Resume a saved session from `.ntcode\ntcode.db` (default: latest) |
| `--ephemeral` | In-memory session (`:memory:`, zero disk history) |
| `--base-url <url>` | OpenAI-compatible API base URL |
| `--api-key <key>` | API key |
| `--model <name>` | Model identifier |
| `--reasoning-effort <lvl>` | Reasoning effort (`low`, `medium`, `high`, `xhigh`) |
| `--mode <audit\|confirm\|yolo>` | Approval policy mode |
| `--yolo` | Auto-approve tool calls (shorthand for `--mode yolo`; `/undo` remains active) |
| `--trust-cwd` | Auto-allow edits inside the current working directory |
| `--plain` | Disable Win32 console colors |
| `--keep-console` | Keep launching console window attached when using `--gui` |
| `--tls-proxy [port]` | Enable loopback HTTP→TLS 1.3 proxy (default `8088`) |
| `--proxy-only [port]` | Run standalone loopback TLS 1.3 proxy until `Ctrl+C` |
| `--no-verify-tls` | Disable TLS certificate verification |
| `--init-config [path]` | Write a starter `ntcode.json` (default: `./ntcode.json`) |
| `--caps [--json]` | Print detected OS capabilities |
| `--self-test [--tls-host H] [--skip-net]` | Run built-in runtime self-tests |
| `--applet <rg\|curl\|jq\|sha256sum\|sha1sum\|md5sum\|unzip> [args...]` | Run a built-in CLI applet |
| `--version` / `--help` | Show version or usage help |

### Configuration & Environment Variables

**Precedence** (highest wins): CLI flags → Environment variables → Workspace overrides (`.ntcode\workspace.json`, safe non-secret subset only: `model`, `reasoning_effort`, `disabled_tools`, `disabled_mcp_servers`, `disabled_skills`) → Global config file → Built-in defaults.

Config file discovery order (unless `--config` is passed):
1. `%USERPROFILE%\My Documents\NTcode\config.json` (or `Documents\NTcode\config.json` on Vista/Win7 via `SHGetSpecialFolderPathW`)
2. `<exe-dir>\ntcode.json`
3. `<exe-dir>\config.json`

*(Pass `--config <path>` explicitly to load a custom file. Saved API keys and provider secrets are encrypted at rest with Windows DPAPI on Win2K+ and protected with owner-only NTFS ACLs.)*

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

**Config JSON keys** (comments and trailing commas allowed): `base_url`, `api_key`, `model`, `reasoning_effort`, `reasoning_history` (`interleaved` / `always` / `drop`), `parallel_tool_calls`, `include_usage`, `prompt_cache_key`, `extra_body`, `max_tokens`, `temperature`, `timeout_ms`, `mcp_timeout_ms`, `verify_tls`, `encrypt_sessions`, `max_turns`, `max_subagents`, `approval_mode`, `trust_cwd`, `plain_ui`, `db_path`, `notify_balloon_turn`, `notify_balloon_approval`, `notify_balloon_control`, `notify_balloon_bg`, `notify_only_unfocused`, `notify_sound_turn`, `notify_sound_approval`, `notify_flash_taskbar`, `notify_sound_style` (`none` / `default` / `asterisk` / `exclamation`).

### Slash Commands

- `/help` — command reference
- `/cd <dir>` — switch workspace folder (rebinds `.ntcode\ntcode.db`, reloads `.ntcode\workspace.json`, and resets conversation)
- `/sessions [delete <id>|purge|vacuum]` — list or manage workspace sessions stored in SQLite
- `/resume [id]` — resume a saved session (default: latest)
- `/compact` — summarize older turns to shrink context window usage
- `/remember [global] <note>` — save a durable Markdown memory note (`.ntcode\memory\*.md` or global `Documents\NTcode\memory\*.md`) and index it
- `/recall <query>` — search cross-thread memory (SQLite FTS5 + optional hybrid `int8` vectors)
- `/memory [status|reindex]` — inspect memory index stats or force a workspace reindex
- `/mcp [refresh [name]]` — list or connect/refresh remote hosted MCP servers
- `/skills [reload|install [all|<name>] [global]]` — list, reload, or install built-in/custom agent skills
- `/judge [on|off|status]` — toggle Stage-2 LLM approval judge (`confirm` mode)
- `/proxy [start [port]|stop|status]` — control the loopback TLS 1.3 proxy bridge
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
ntcode.exe --applet rg [-i] [-g *.c] [-m N] [-o] [-n|-N] [-c] [--max-columns N] [-e <pat>] [pattern] [path|-]
ntcode.exe --applet curl [-X METHOD] [-H "K: V"] [-d DATA] [-o FILE] [-D FILE] [-C -] [-I] [--retry N] [-w FMT] [-f] [-s] [-S] [-L] [-i] [-k] <url>
ntcode.exe --applet jq [-r] [-e] [query] [file]
ntcode.exe --applet sha256sum [-c CHECKSUM_FILE] [FILE ...]   # also sha1sum, md5sum
ntcode.exe --applet unzip [-l | -t] [-o] [-q] [-d DIR] <archive.zip> [entry ...]
```

*(Note: `curl -L` / `--location` follows up to 5 HTTP 3xx redirects and strips `Authorization`, `Cookie`, and `Proxy-Authorization` headers on cross-origin hops.)*

## License

NTcode is licensed under the [Blue Oak Model License 1.0.0](LICENSE).

See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for licenses and notices of vendored dependencies and embedded CA certificates.

---

<p align="center">
  <img src="docs/assets/gemini-agy-orchestrator.gif" width="88" height="31" alt="Made with Google Gemini (Gemini 4 Neon &amp; Helium) in Antigravity IDE" />
</p>
