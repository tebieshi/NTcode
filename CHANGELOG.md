# Changelog

All notable changes to NTcode are documented in this file.

## [1.10.1] - 2026-12-30

### Fixed & Improved
- **Multi-Line `proc_exec` & Background Tasks (`src/core/bg_tasks.h/.c`, `src/tools/proc_tools.h/.c`):** Commands containing `\n`/`\r` are now written to an owner-only temporary `.cmd` script (`@echo off` + CRLF normalization), executed via `cmd.exe /D /C call "<temp.cmd>"`, and cleaned up automatically on exit — preventing `cmd.exe /C` from silently dropping lines after the first newline.
- **Upgraded `rg` Applet (`src/applets/applets.c`):** Added piped `stdin` search (`curl ... | rg ...` or `-`) plus `-m`/`--max-count`, `-o`/`--only-matching`, `-n`/`-N`, `-c`/`--count`, `-e`/`--regexp`, `--max-columns`, `--no-filename`, `-H`, `--no-heading`, `--color`, combined short flags, and `--` handling.
- **Bold (`**...**`) Formatting in GUI Thinking Blocks (`src/platform/win32_gui.c`):** Added line-buffered `NT_COL_DIM` thinking-block rendering so `**bold**` spans render in bold dim monospace live while streaming and after theme switches (without touching non-thinking `NT_COL_DIM` lines such as tool arg previews).
- **Host Unit Test (`tests/test_m1_host.c`):** Added `multiline_proc_batch_v1101` (`49/49` total).

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, help banners, and Win32 `VS_VERSION_INFO` to `1.10.1`.

## [1.10.0] - 2026-12-30

### Added
- **System Tray Balloon Notifications, Alert Sounds & Taskbar Flash (`src/platform/win32_gui.c`):** Upgraded the tray icon to `NOTIFYICONDATAW_V2_SIZE` (`NIF_INFO` / `NIN_BALLOONUSERCLICK`, stock Win2K `shell32.dll` v5.0 — zero new DLLs) with balloons for **turn completed**, **tool approval required**, **desktop / UI control active** (`win32_ui` / `input_send`, 15s debounce), and **background task / subagent finished**, plus click-balloon-to-focus, unfocused-only filter, selectable `MessageBeep` sound styles (`none`, `default`, `asterisk`, `exclamation`), approval prompt alert sound, and `FlashWindowEx` taskbar flashing.
- **4th Settings Tab — `Notifications` (`src/core/config.h/.c`, `src/platform/win32_gui.c`):** Added global-only `notify_*` config keys and a new **Settings → Notifications** tab with checkboxes, sound style picker, and a live **Test** button (workspace config cannot override notification settings).
- **Host Unit Test (`tests/test_m1_host.c`):** Added `notifications_config_v110` (`48/48` total).

### Fixed
- **Approval Dialog Dynamic Height (`src/platform/win32_gui.c`):** Measured wrapped `Tool: ...\nReason: ...` height with `DrawTextW(..., DT_CALCRECT | DT_WORDBREAK)` and expanded the dialog/controls dynamically (`head[320]` → `head[512]`) so multi-line Stage-2 Judge reasons never clip.
- **Stage-2 Judge Rationale Truncation & Payload Ceiling (`src/core/agent_loop.c`, `src/core/judge.c`):** Expanded `reason` / `jreason` buffers from `160` to `384` bytes (`jline` `220` → `440`) and raised the untruncated Judge argument ceiling from `1,600` to `8,192` bytes while keeping the fail-safe *"never judge truncated arguments"* invariant.
- **`fs_read` GIF Clickable Link (`src/platform/win32_gui.c`):** Added `"GIF,"` to the tool-result image tag check so `fs_read` GIF lines render as clickable `[View <file>.gif]` links + inline thumbnails.
- **Same-Turn Inline Thumbnail Deduplication (`src/platform/win32_gui.c`):** Avoided re-embedding the exact same image OLE thumbnail twice in one turn when the assistant links a file already shown by `screen_capture` or `fs_read` (keeping the clickable link intact).

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, help banners, and Win32 `VS_VERSION_INFO` to `1.10.0`.

## [1.9.3] - 2026-12-30

### Security & Dependencies
- **Upgraded mbedTLS `3.6.3` → `3.6.8` LTS (`scripts/fetch_deps.sh`):** Updated to the latest 3.6 LTS security and bug-fix release. Made `fetch_deps.sh` version-aware via `third_party/mbedtls/.ntcode-version` so existing checkouts re-extract cleanly on upgrades.
- **Win2K SP4 / XP Compatibility Verified:** Clean cross-compile passes with `0` warnings in `src/`, `pei-i386` Subsystem `5.0`, the exact same `10` stock Win2K SP4 DLLs (`435` imported symbols, zero `bcrypt.dll`/`getaddrinfo`/`GetTickCount64`), and `0` `%xmm` SSE instructions.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, help banners, and Win32 `VS_VERSION_INFO` to `1.9.3`, and updated active `mbedTLS 3.6.8` references in `README.md`, `THIRD_PARTY_LICENSES.md`, and embedded `.chm` help pages.

## [1.9.2] - 2026-12-30

### Added
- **2 New Built-in Playbooks (`src/core/skills.c`):** Added **`wayback-archive`** (CDX JSON lookup via `curl -sSL | jq`, raw `id_`/`im_` Wayback fetches, polite delays, and `fs_read` review) and **`retro-web-dev`** (IE5/IE6 HTML 4.01 `<table>` layouts, Classic ASP/ColdFusion, Jet 4.0 `.mdb` via `ADOX.Catalog`, TLS 1.3 loopback proxy APIs, and live IE6 visual diffing), bringing the built-in collection to **6 playbooks** with dynamic menu counts (`src/platform/win32_gui.c`).
- **Real `curl -L` Redirect Following (`src/net/http_sse.h/.c`, `src/applets/applets.c`):** Added `nt_http_extract_header()`, `nt_http_resolve_redirect_url()`, and `nt_http_same_origin()`. `curl -L` / `--location` (including short clusters like `-sSL`) now follows up to 5 HTTP `301`/`302`/`303`/`307`/`308` redirects across `http://`/`https://` only, strips `Authorization`/`Cookie`/`Proxy-Authorization` cross-origin, and handles `303` / `301`/`302` POST-to-GET conversion.
- **GIF Image Support (`src/platform/win32_imgview.c`, `src/core/md_lite.h/.c`, `src/tools/fs_tools.c`, `src/core/tools_dispatch.c`):** Enabled `STBI_ONLY_GIF` (first-frame decode) in `stb_image.h` and `GIF87a`/`GIF89a` detection across `fs_read`, the built-in Image Viewer, inline transcript thumbnails, and local Markdown image links.
- **3 New Host Unit Tests (`tests/test_m1_host.c`):** `builtin_playbooks_v192`, `md_gif_image_target`, and `http_redirect_helpers` (`47/47` total).

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, help banners, and Win32 `VS_VERSION_INFO` to `1.9.2`.
- Updated `README.md`, `THIRD_PARTY_LICENSES.md`, and embedded `.chm` help pages (`docs/help/`) for the 6 playbooks, `curl -L` redirect support, and `.gif` viewing.

## [1.9.1] - 2026-12-29

### Fixed
- **Settings → Appearance groupbox overlap (`src/platform/win32_gui.c`):** Expanded the top groupbox (`Transcript & Privacy (Global)`) height from `94` to `108` px so the `Encrypt session history in SQLite` checkbox sits cleanly inside the border, and shifted `Configuration Files (Read-Only)` down by `14` px (`y = 122`).

### Changed
- **Settings → Agent `Prompt cache key` (`src/platform/win32_gui.c`):** Replaced the wide plain textbox with an aligned editable `CBS_DROPDOWN` combobox (`auto`, `none`, or custom key) plus an inline `(auto, none, or custom)` hint.
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, help banners, and Win32 `VS_VERSION_INFO` to `1.9.1`.

## [1.9.0] - 2026-12-29

### Added
- **Shared Security Primitives (`src/core/sec.h/.c`):** Volatile secret zeroing (`nt_sec_zero`), RFC 7230 HTTP header/method/CRLF validation, dynamic System32 `crypt32.dll` DPAPI encryption/decryption (`dpapi:<base64>`, zero new static DLL imports), active secret redactor (configured keys, `Authorization: Bearer`/`Basic`, and common token prefixes), dynamic `SetDllDirectoryW(L"")` DLL search hardening, System32/Windows directory DLL & executable resolvers, and stock Win2K NTFS owner-only DACL helper (`nt_sec_restrict_file_acl`).
- **Session Privacy & Cleanup (`src/core/store.h/.c`, `src/core/agent_loop.c`, `src/main.c`, `src/platform/win32_gui.c`):**
  - Opt-in global `encrypt_sessions` toggle (**Settings → Appearance**) to DPAPI-encrypt message bodies (`content`, `reasoning_content`, `tool_calls_json`) in SQLite.
  - `--ephemeral` CLI flag running SQLite purely in memory (`:memory:`).
  - `PRAGMA secure_delete = ON`, automatic orphan `blobs` garbage collection on undo/delete, `nt_store_delete_session()`, `nt_store_purge_sessions()`, and `nt_store_vacuum()`.
  - Extended `/sessions [delete <id>|purge|vacuum]` slash command and added **Delete** / **Purge Others** buttons in **File → Sessions / Resume...**.
- **6 New Host Security Tests (`tests/test_m1_host.c`):** `sec_redaction_and_crlf`, `workspace_security_boundary`, `store_delete_purge_and_gc`, `policy_security_hardening`, `judge_parser_hardening`, and `tls_proxy_security_hardening` (44/44 total).

### Fixed
- **Untrusted Workspace & Secret Storage (`config.c`, `skills.c`, `agent_loop.c`, `llm_client.c`, `judge.c`, `subagent.c`, `win32_gui.c`):**
  - Removed implicit CWD `./ntcode.json` auto-loading (must pass `--config` explicitly).
  - Hardened `.ntcode\workspace.json`: approval/trust may only *tighten* (never escalate to `yolo` or `trust_cwd: true`), workspace `disabled_*` lists union with global lists (and `nt_session_set_cwd` restores `base_cfg.disabled_*`), and `extra_body` is rejected from workspace configs while `llm_client.c` skips reserved core keys.
  - Blocked workspace skills from shadowing global skills and skipped `FILE_ATTRIBUTE_REPARSE_POINT` during skill discovery.
  - Fixed Settings & Setup Wizard silently saving env-supplied `api_key` to disk in plaintext.
  - Fixed cross-provider API key leakage in `judge.c` and `subagent.c` when switching to a keyless/local provider.
  - Added active secret redaction before writing SQLite messages, `.ntcode\tasks\*.log`, and saved transcripts (with `WriteFile` error checking and NTFS ACLs).
  - Zeroed API keys in memory on free/remove/exit and added `TLS-UNVERIFIED` / `EPHEMERAL` status bar indicators.
- **Policy, Path, Judge, COM, DLL & Tool Boundaries (`policy.c`, `judge.c`, `com_tools.cpp`, `proc_tools.c`, `win32_ui.c`, `os_caps.c`, `win32_help.c`, `win32_imgview.c`, `a11y_tools.cpp`, `os_tools.c`):**
  - Dynamic path normalization (`GetFullPathNameW`), rejecting UNC/device/NTFS ADS/DOS device/reparse-point paths; expanded sensitive paths (`.ntcode\`, `ntcode.json`, `.git\hooks\`, `Startup`, `8.3` names); guarded sensitive/UNC `fs_read`/`fs_glob`/`fs_grep`.
  - Tightened `proc_exec` `args.cwd`, CWD binary shadowing checks, `git`/`rg`/`type`/`dir` safe-readonly checks, caret-stripped expanded danger command list, expanded `reg_write` persistence keys, and `allow_turn` hard-danger guard.
  - Expanded `nt_policy_is_hard_danger()` to include `com_eval`, `svc_manage`, `input_send`, and mutating `win32_ui`.
  - Hardened Stage-2 Judge: rejects args > 1600 bytes (no silent truncation), structured JSON prompt, fenced/last-object verdict parsing.
  - Removed `CoCreateInstance` fallback from read-only `com_inspect`.
  - Blocked `win32_ui` mutating actions against NTcode's own PID.
  - Isolated shims in per-PID `%TEMP%\ntcode-shims-<pid>` (reparse check + ACL) and expanded stripped env vars.
  - Hardened DLL search order (`SetDllDirectoryW(L"")`), resolved system DLLs/executables from `System32`/`Windows`, and quoted `notepad.exe` log paths.
- **TLS Proxy & HTTP Client (`tls_proxy.c`, `http_sse.c`, `tls_sock.c`, `mcp_client.c`, `applets.c`):**
  - Removed wildcard `Access-Control-Allow-Origin: *` / `Allow-Headers: *`, enforced HTTPS-only upstream targets, blocked loopback/unspecified/link-local/obfuscated IP literals plus DNS-resolved SSRF checks.
  - Added strict digit-only/duplicate `Content-Length` validation and rejected `Transfer-Encoding: chunked` (`501`).
  - Switched Windows listener to `SO_EXCLUSIVEADDRUSE` and refcounted `NtTlsProxy` to fix stop-time use-after-free.
  - Enforced CRLF/control-char/RFC 7230 token checks across HTTP, proxy, MCP, and `curl`; rejected `nt_tls_connect` if all CA certs fail to parse; warned when sending keys over non-loopback `http://`.
- **CHM Help IE5/IE6 Polish (`docs/help/*.htm`):** Replaced HTML5-only `&approx;` and Win2K/XP-unsupported symbol entities in `gui.htm` with crisp ASCII descriptions, and replaced `&rarr;` menu arrows across 6 help pages with `&gt;`.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, help banners, and Win32 `VS_VERSION_INFO` to `1.9.0`.

## [1.8.1] - 2026-12-29

### Fixed
- **CHM `hhctrl.ocx` crash (`scripts/gen_chm.py`):**
  - Fixed `/#WINDOWS` 196-byte `HH_WINTYPE` layout to match exact 32-bit `<htmlhelp.h>` offsets (`iNavWidth` at `0x4C`, `pszToc`/`pszIndex`/`pszFile`/`pszHome` at `0x60`–`0x6C`, `fsToolBarFlags` at `0x70`, `fNotExpanded`/`curNavType`/`tabpos` at `0x74`–`0x7C`). Previously, `fsToolBarFlags` was written into `pszIndex`, causing `hhctrl.ocx` to dereference an out-of-bounds `#STRINGS` offset and crash at `00037d0a` on Windows XP SP3.
  - Corrected `fsValidMembers` (`0x2772`), `fsWinProperties` (`0x00043120`, omitting Search tabs since `$FIftiMain` is absent), and `fsToolBarFlags` (`0x0000384E`).
  - Set `/#TOPICS` `visibility` to `6`.
  - Fixed `PMGL`/`PMGI` `free_space` to `CHUNK_SIZE - pos` (matching `itss.dll`/`chmlib`, which compute `entries_end = 4096 - free_space`) and `PMGL` `quickref_step` to `1 + (1 << density)` (`5` for density `2`).
- **Out-of-process Help launcher (`src/platform/win32_help.c`):** Primary launch now invokes stock `hh.exe` via `ShellExecuteW` so any host `hhctrl.ocx` fault cannot crash NTcode; keeps dynamic `hhctrl.ocx!HtmlHelpW` as a fallback and avoids `FreeLibrary(g_hhctrl)` on teardown to prevent unload races.

### Added
- **Strict CHM metadata verifier (`scripts/gen_chm.py --verify`):** Now validates exact `PMGL` `free_space` and quickref footer offsets, `/#WINDOWS` header/flags/offsets against `/#STRINGS`, and `/#TOPICS` → `/#URLTBL` → `/#URLSTR` bounds and target existence.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, help banners, and Win32 `VS_VERSION_INFO` to `1.8.1`.

## [1.8.0] - 2026-12-29

### Added
- **Embedded Compiled HTML Help (`.chm`) Rich Help (`scripts/gen_chm.py`, `docs/help/*`, `src/platform/win32_help.h/.c`):**
  - Pure-Python ITSF v3 `.chm` compiler with built-in `--verify` roundtrip validator (zero third-party build deps, zero binary blobs checked into git).
  - 10 classic MSDN / Win2K Resource Kit-styled HTML 4.01 help topics (IE5/IE6/IE8-safe CSS), collapsible Contents tree, 50-entry alphabetical Index, and Favorites tab (no broken Search tab).
  - Embedded as `RCDATA` resource `202` and extracted on demand to `Documents\NTcode\ntcode.chm` (without `Zone.Identifier` blocking on XP SP2+/Win7). Launches via dynamic `hhctrl.ocx!HtmlHelpW` with `hh.exe` fallback, zero new static DLL imports, and `HH_CLOSE_ALL` on exit.
  - Wired to **Help → Help Topics... (`F1`)**, main window **`F1`**, context-sensitive **`F1`** in **Settings** (`getting-started.htm`) and **Undo / Mutations Inspector** (`safety.htm`).

### Fixed
- **Capture prompt hint (`src/core/agent_loop.c`):** Added explicit guidance that `screen_capture(hwnd=...)` handles occluded windows automatically so the model skips redundant `win32_ui(focus)` calls.
- **Zero compiler warnings (`src/platform/win32_riched_img.cpp`):** Marked `StaticBmpDataObject final` and invoked explicit destructor + `free(this)` in `Release()` to eliminate `-Wdelete-non-virtual-dtor`.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.8.0`.

## [1.7.2] - 2026-12-29

### Added
- **Hybrid Unicode Symbol & Emoji Display (`src/core/md_lite.h/.c`, `src/platform/win32_gui.c`, `assets/ntcode.rc`):** Embedded `DejaVuSans.ttf` (2.37) as an `RCDATA` resource loaded purely in-memory via stock Win2K `AddFontMemResourceEx`. Normal transcript runs stay in hand-hinted `Tahoma`/`Courier New`, while BMP symbols (`→ ← ✓ ✗ ⚠ ☐ ☑ ★ ≠ ≤ ≥ ≈`, math, box drawing) switch seamlessly to `DejaVu Sans`. `nt_md_normalize_display_glyphs()` strips invisible variation selectors/ZWSP/ZWJ, normalizes sneaky narrow spaces/hyphens, upgrades `✅`/`❌`/`⭐`, and maps non-BMP emojis to concise tags (`[*]` for unmapped) without mutating stored history.
- **Smart `screen_capture(hwnd=...)` (`src/tools/vision_tools.c`, `src/core/tools_dispatch.c`):** Tries dynamic `user32.dll!PrintWindow` first on XP/Vista/Win7 to capture occluded windows cleanly without stealing focus or flickering; falls back to automatic focus-capture-restore `BitBlt` on Windows 2000 SP4 (or iconic windows / blank `PrintWindow`). Added optional `bring_to_front` (default `true`) and `"capture_method"` in the JSON response.
- **Auto-Launch GUI on Explorer Double-Click (`src/main.c`):** Automatically launches the native GUI (and Setup Wizard on first run) when double-clicked from Explorer (`GetConsoleProcessList == 1` on XP+; fresh `(0,0)` console / `explorer.exe` parent fallback on Win2K). Added `--cli` override to force console mode.

### Changed
- Renamed **"Trust current directory"** → **"Always trust workspace (auto-allow edits inside CWD)"** in Setup Wizard and Settings, and **Mode → Always Trust Workspace** in the menu bar.
- Updated `scripts/fetch_deps.sh`, `CMakeLists.txt`, and `THIRD_PARTY_LICENSES.md` for `DejaVuSans.ttf`.
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.7.2`.

## [1.7.1] - 2026-12-29

### Added
- **Inline `IRichEditOle` Transcript Thumbnails (`src/platform/win32_riched_img.h/.cpp`, `src/platform/win32_gui.c`):** Stock Windows 2000 `riched20.dll` OLE static bitmap embedding (`CreateILockBytesOnHGlobal` + `OleCreateStaticFromData` + `IRichEditOle::InsertObject`, zero new DLLs, `-fno-exceptions -fno-rtti -nostdinc++`). Renders downscaled thumbnails (max `320×200`, 1px border, alpha checkerboard, capped at 10 per session) directly beneath `screen_capture` / image `fs_read` results and local Markdown image links. Clicking a thumbnail opens the full-resolution Image Viewer (Shift+click copies path); clipboard copy cleanly skips `0xFFFC` object placeholders.
- **Global Toggle for Inline Thumbnails (`show_inline_images`):** Defaults to `true`, saved strictly in global `config.json` (ignored in `.ntcode\workspace.json`), exposed in both **Settings → Appearance** and **View → Show Inline Image Thumbnails**.
- **Multimodal `fs_read` Image Attachment (`src/tools/fs_tools.c`, `src/tools/vision_tools.c`, `src/platform/win32_imgview.c`):** Shared `nt_img_decode_rgba()` helper allows `fs_read` to inspect local `.png`/`.bmp`/`.jpg`/`.jpeg` files directly, compositing alpha over white, downscaling oversized images (`<= 1024px`, `<= 1 MB`), and attaching them as `data:image/png;base64,...` to the next multimodal LLM turn.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.7.1`.

## [1.7.0] - 2026-12-29

### Added
- **Built-in Native Win2K Image Viewer (`src/platform/win32_imgview.h/.c`):** Modeless Win32 viewer using vendored `stb_image.h` (`STBI_NO_SIMD`, `STBI_ONLY_PNG`, `STBI_ONLY_BMP`, `STBI_ONLY_JPEG`) and stock `gdi32.dll` `CreateDIBSection` + `HALFTONE` `StretchDIBits` (zero new static DLL imports; dynamic `comdlg32!GetSaveFileNameW` for Save BMP). Supports **Fit / 1:1**, zoom steps (`25%..400%`, wheel, `+`/`-`/`0`/`1`), drag-panning & scrollbars, transparency checkerboard, **Copy (`CF_DIB`)**, **Save BMP...**, **Reveal in Explorer**, **Reload (`F5`)**, `Esc` close, and up to 8 open windows.
- **Markdown Image Links & Local Image Detection (`src/core/md_lite.h/.c`):** Added `![alt](path)` parsing (`NT_MD_FLAG_IMAGE`, stripping leading `!` and deriving basename labels when alt is empty) and `nt_md_is_local_image_target()` with `file://`, `%XX`, and `.png`/`.bmp`/`.jpg`/`.jpeg` handling.
- **Integrated Entry Points (`src/core/agent_loop.c`, `src/platform/win32_gui.c`):** `screen_capture` result lines now render a clickable `[View <file>]` link; clicking local image links in the transcript opens the Image Viewer (Shift+click still copies the path); Workspace tree files support double-click and right-click **View Image** (default menu item).

### Changed
- Updated `scripts/fetch_deps.sh`, `CMakeLists.txt`, and `THIRD_PARTY_LICENSES.md` for `stb_image.h`.
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.7.0`.

## [1.6.1] - 2026-12-29

### Fixed
- **Win32 dynamic menu `&` escaping (`src/platform/win32_gui.c`):** Added `escape_menu_ampersands_w()` so literal `&` characters in dynamic menu items (such as the `HTA & WSH Scripting` built-in playbook) are doubled to `&&` before `AppendMenuW` instead of being swallowed as accelerator prefixes.

### Added
- **Built-in `curl` applet flags (`src/applets/applets.c`):** Added `-A` / `--user-agent` (overrides or sets `User-Agent`), `-m` / `--max-time` (request timeout in seconds, clamped to `1..600`, default `30`), and `--connect-timeout` compatibility handling (used when `-m` is unset).

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.6.1`.

## [1.6.0] - 2026-12-29

### Added
- **Upgraded Base Operating Prompt (`src/core/agent_loop.c`):** Added concise guidance for stock Win2K/XP missing binaries & `Microsoft.XMLHTTP` fallback, the Job Object / GUI launch rule (use `proc_exec(background=true, is_daemon=true)` or `WScript.Shell.Run` for persistent `.hta`/GUI apps), an explicit **Inspect → Act → Verify** workflow, and `research` subagent / `subagent_wait` vs. `notify_on_done` etiquette.
- **Stage-2 LLM Approval Judge (`src/core/judge.h/.c`, `src/core/policy.h/.c`):** Optional fail-safe safety evaluator for gray-area `confirm`-mode tool calls. Hard-danger boundaries (`nt_policy_is_hard_danger`: system paths, destructive commands, sensitive Registry keys, `worker` subagents) always escalate directly to human confirmation. Supports global-only `approval_judge`, `judge_provider`, and `judge_model` (falling back to `subagent_model` → active model), **Mode → Stage-2 LLM Approval Judge**, **Capabilities → Model → Use for Approval Judge** (`[Judge]` badge), and `/judge [on|off|status]`.
- **4 Built-in Legacy Playbooks (`src/core/skills.h/.c`):** Embedded CRLF-ready skills (`win2k-hardening`, `hta-and-scripting`, `sys-diagnostics`, `retro-dev-workflow`), installable into workspace or global skills via **Capabilities → Skills → Install Built-in Playbooks** or `/skills install [all|<name>] [global]`.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.6.0`.

## [1.5.1] - 2026-12-29

### Fixed
- **IE5-friendly TLS proxy status page & MIME handling (`src/net/tls_proxy.h/.c`):** `GET http://127.0.0.1:8088/` now serves a classic Win2K-styled HTML 4.01 status page (with live request/error counters and clickable test links) to browsers, and `GET /_ntcode/status` serves `text/plain; charset=utf-8` to `MSIE` user agents (since IE5 predates RFC 4627 `application/json` and prompts to download it) while keeping `application/json` for API/script callers.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.5.1`.

## [1.5.0] - 2026-12-29

### Added
- **Local Modern-TLS 1.3 Proxy Bridge — Phase 1 (`src/net/tls_proxy.h/.c`):** Added a safe loopback-only (`127.0.0.1:<port>`, default `8088`, zero cert-store or Registry changes) HTTP→TLS 1.3 gateway powered by `mbedTLS 3.6.3`. Supports path-prefix (`/https://host/path`), `X-NTcode-Target` header (origin + path joining), forward-proxy absolute URIs, built-in `/_ntcode/status` JSON health endpoint, CORS headers (`Access-Control-Allow-Origin: *`), `X-NTcode-TLS-Protocol` / `X-NTcode-TLS-Cipher` response headers, self-loop blocking, hop-by-hop header stripping, `Accept-Encoding: identity` for legacy clients, and a 8-worker concurrency cap.
- **CLI, Slash Command, GUI & Global Config:** Added `--tls-proxy [port]`, `--proxy-only [port]`, `/proxy [start [port]|stop|status]`, **Tools → TLS 1.3 Proxy Bridge (127.0.0.1)** menu toggle, live `TLS:<port>` status-bar badge, and global-only `tls_proxy_enabled` / `tls_proxy_port` controls in **Settings → Agent**.
- **HTTP Parser Polish (`src/net/http_sse.c`, `src/net/tls_sock.h`):** Added `HEAD` / `204` / `304` bodyless-response completion so proxied `HEAD` and `204` requests never hang, and bumped `NtUrl.path` from `512` to `1024` bytes.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.5.0`.

## [1.4.1] - 2026-12-29

### Fixed
- **Task & subagent JSON `(null result)` use-after-free (`src/core/tools_dispatch.c`):** Fixed `handle_task_list`, `handle_task_output`, `handle_subagent_list`, and `handle_subagent_output` freeing their backing buffers before calling `yyjson_mut_write()` (which reads zero-copy string pointers). Added `YYJSON_WRITE_ALLOW_INVALID_UNICODE` so raw OEM/CP437 console bytes never fail serialization.
- **`subagent_wait` output & duplicate auto-wakeup suppression:** `subagent_wait` now returns the subagent's final `"output"` once finished and marks the subagent as `waited`, suppressing redundant queued `notify_on_done` auto-wakeups both in `subagent.c` and in the GUI's `WM_APP_TURN_DONE` queue.
- **Activity Panel & Viewer polish (`src/platform/win32_gui.c`):** Widened the **Background Tasks** `State` column (`56` → `64px`) so `stopped*` fits cleanly, and enabled word-wrap inside the **Subagent Live Transcript Viewer** (keeping horizontal scrolling for raw background task logs).

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.4.1`.

## [1.4.0] - 2026-12-29

### Added
- **Background Tasks (`src/core/bg_tasks.h/.c`):** Extended `proc_exec` with `background`, `label`, `is_daemon` (no timeout, no completion wakeup), and `notify_on_exit` (auto-wakes the agent on finish even when idle), plus `task_list`, `task_output`, and `task_stop` tools. Each task runs under a Win2K-safe Job Object, drains stdout/stderr into a 64 KB circular ring buffer and `.ntcode\tasks\task_<id>.log`, and cleans up all child processes on stop or exit.
- **Built-in Subagents (`src/core/subagent.h/.c`):** Added `subagent_spawn`, `subagent_list`, `subagent_output`, `subagent_wait`, and `subagent_stop` tools (24 built-in tools total). Supports `research` (read-only, locked in `audit` mode) and `worker` (inherits approval policy with serialized GUI approval guard) roles, activates global `subagent_provider` / `subagent_model` overrides, blocks nested subagent spawning, and enforces global `max_subagents` (`1..4`, default `2`, exposed on **Settings → Agent**).
- **GUI Collapsible Activity Panel & Live Log Viewer:** Added a hidden-by-default right-side split panel (**View → Activity Panel**, **Tools → Tasks & Subagents Panel**, `Ctrl+Shift+T`, or double-clicking the status bar) with **Subagents** on top, **Background Tasks** on bottom, draggable vertical/horizontal splitters, status bar `BG:` counter, modeless 500ms-refreshing **Live Log / Transcript Viewer** (with **Stop** and **Open in Notepad**), and queued async auto-wakeup delivery.
- **Slash Commands & SQLite Concurrency:** Added `/tasks` and `/subagents` slash commands, serialized shared MCP calls via `CRITICAL_SECTION`, and flipped `SQLITE_THREADSAFE=1` (Serialized mode using stock Win2K `CriticalSection` APIs, zero new DLLs).

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.4.0`.

## [1.3.2] - 2026-12-28

### Fixed
- **Nested inline Markdown parsing:** `**bold**` and `*italic*` now recursively parse nested inline `` `code` ``, `[label](url)` links (including backticked labels like `` [`repo`](url) ``), and bare URLs using composable `NT_MD_FLAG_BOLD` / `NT_MD_FLAG_ITALIC` / `NT_MD_FLAG_CODE` flags.

### Changed
- **Clean titled links with full-URL preservation:** Titled Markdown links (`[label](url)`) now display only the styled clickable link title in the transcript while still copying the clean URL on click, automatically expanding to `label (https://...)` with CRLF line endings when copying a selection (`Ctrl+C` / `Ctrl+Insert` / `WM_COPY`), and preserving the full raw Markdown URLs in **File → Save Transcript**.
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.3.2`.

## [1.3.1] - 2026-12-28

### Added
- **Smart Markdown pipe-table rendering:** Compact tables render as aligned monospace grids with shaded bold headers and rules; wide/prose tables render as clean indented cards with bold column labels, inline code pills, and clickable links so long text wraps cleanly without breaking columns.
- **Click-to-copy URLs in transcript:** Theme-aware underlined links (both `[label](url)` and auto-detected bare `http://`/`https://` URLs) display a hand cursor on hover and copy the clean URL straight to the Windows clipboard on click (with status-bar confirmation) instead of launching IE5.
- **Inline Markdown on `You>` prompts:** Backticked `` `code` ``, **bold**, *italic*, and URLs inside your own prompts now render with the same styling both live and on resumed sessions.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.3.1`.

## [1.3.0] - 2026-12-28

### Added
- **`RichEdit20W` Markdown-lite rendering (`src/core/md_lite.c`):** Assistant replies now render real **bold**, *italic*, tinted monospace inline `` `code` ``, fenced code blocks, headings, bullets (`•`), horizontal rules, and styled links both live during streaming and across theme switches.
- **Transcript themes (`View` menu & global `ui_theme`):** Added **Classic Paper**, **CRT Green**, and **CRT Amber** themes persisted in global `config.json` with instant in-place re-rendering.
- **`Ctrl+F` / `F3` Find in Transcript:** Added a modeless native Win2K Find dialog backed by `EM_FINDTEXTEXW` (with **Match case**, wrap-around, and `ES_NOHIDESEL`).
- **Drag-and-drop files (`WM_DROPFILES`):** Drop files or folders from Explorer onto NTcode or its prompt box to insert relative (or full), space-quoted paths directly.
- **Workspace tree context menu:** Right-clicking items in **Workspace** offers **Reveal in Explorer**, **Open in → Notepad** (files), **Open in → Command Prompt (cmd)** (folders), **Open in → PowerShell** (folders, when detected at startup via `PATH` or `WindowsPowerShell\v1.0\powershell.exe`), and **Insert Path in Prompt**.
- **3-tab Settings dialog:** Added **Appearance** tab (theme + read-only global/workspace config paths) and added `reasoning_history` & `prompt_cache_key` to the **Agent** tab, with `Ctrl+Tab` / `Ctrl+Shift+Tab` tab cycling.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.3.0`.

## [1.2.5] - 2026-12-28

### Added
- **Global `mcp_timeout_ms` & global-only `max_turns`:** Added `mcp_timeout_ms` (default `60000` ms / `60 s`, range `1000..600000`) to global `config.json`, expanded `max_turns` range to `1..500`, and enforced global-only scope so `.ntcode\workspace.json` never overrides `timeout_ms`, `mcp_timeout_ms`, or `max_turns`.
- **Native tabbed Settings dialog (`SysTabControl32`):** Rebuilt **Settings** as a classic Windows 2000 tabbed property dialog with **Connection** and **Agent** tabs (`Ctrl+Tab` cycling, `BS_GROUPBOX` sections, NTcode titlebar icon), exposing **Max tool steps / turn**, **MCP timeout (sec)**, **LLM timeout (sec)**, and **Verify TLS certificates**.

### Fixed
- **MCP timeout & readable timeout errors:** Raised Streamable HTTP and legacy SSE MCP timeouts from `25 s` (and `12–20 s` SSE sub-timeouts) to the configurable `mcp_timeout_ms` (`60 s` default), mapped plain HTTP `WSAETIMEDOUT` to `MBEDTLS_ERR_SSL_TIMEOUT`, and replaced raw `-26624` messages with `"request timed out after N s"`. Also included the configured step count in the `max_turns` error message.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.2.5`.

## [1.2.4] - 2026-12-28

### Fixed
- **Blank 0-message session accumulation:** Opening NTcode fresh, switching workspaces, or clicking **New Session** now reuses the most recent unused blank session (0 messages and 0 mutations) and refreshes its model/CWD/timestamp instead of inserting a new empty row into `.ntcode\ntcode.db`.
- **Automatic cleanup of duplicate empty sessions:** Older duplicate 0-message/0-mutation rows are pruned automatically when reusing a blank session, and an unused current session is deleted when switching workspaces (`/cd` / Open Workspace) or resuming another session. Sessions with recorded mutations are always preserved.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.2.4`.

## [1.2.3] - 2026-12-28

### Fixed
- **Status bar flicker offset & ComboBox overlap:** Reduced the `Mode` combobox drop-list height from `120` to `80` (still fits all 3 items cleanly on `Tahoma 8pt`) so its bounding rectangle stays strictly `12px` above the status bar instead of overlapping `28px` into it starting at `x = pad + 42`.
- **Splitter drag ghosting:** Switched `layout_controls()` to atomic `BeginDeferWindowPos` / `DeferWindowPos` / `EndDeferWindowPos` positioning for all 18 controls above the status bar, and invalidated the exact splitter gutter + etched splitter controls cleanly on drag.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.2.3`.

## [1.2.2] - 2026-12-28

### Fixed
- **`Mode:` label paint artifact on maximize:** Added `WS_CLIPSIBLINGS` to the main `STATIC` labels and `Mode` combobox, and explicitly invalidated/updated `h_lbl_mode` on `WM_SIZE` and layout changes so `"Mode:"` always renders crisply on Windows 2000.
- **Zero-flicker status bar during splitter drags:** Cached `last_cw`/`last_ch` so `layout_controls()` skips resizing/rebuilding the status bar unless the window dimensions actually changed, and replaced whole-window `InvalidateRect(hwnd, NULL, TRUE)` during splitter drags with tight strip invalidations clipped strictly above the status bar.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.2.2`.

## [1.2.1] - 2026-12-28

### Fixed
- **Win2K `SysTreeView32` checkboxes:** Explicitly cleared `TVIS_STATEIMAGEMASK` via `TVM_SETITEMW` after `TVM_INSERTITEMW` (classic `comctl32.dll` v5.81 ignores `state=0` during insert on `TVS_CHECKBOXES` trees) and guarded non-toggleable nodes against `Space`, removing empty checkboxes from **Providers & Models**, **Tools**, **MCP Servers**, **Skills**, and model nodes.
- **Splitter label redraw:** Invalidated sidebar/pane `STATIC` labels on layout and repainted the window during/after splitter drags so etched splitter lines leave zero ghost trails over `"Prompt (Ctrl+Enter to send)"`.

### Changed
- Bumped version strings, `User-Agent`, MCP `clientInfo.version`, and Win32 `VS_VERSION_INFO` to `1.2.1`.

## [1.2.0] - 2026-12-28

### Added
- **Remote Hosted MCP Client (`src/net/mcp_client.c`):** Implements both **Streamable HTTP** (`POST` JSON-RPC 2.0 returning JSON or `text/event-stream`, capturing `Mcp-Session-Id`) and legacy **HTTP+SSE** (`GET` + `event: endpoint` + `POST`) directly on top of `mbedTLS 3.6.3` + `http_sse.c` + `yyjson`. Includes built-in 1-click presets for **Microsoft Learn MCP**, **grep.app (GitHub Search)**, and **You.com Search MCP**, automatic `mcp_<server>_<tool>` schema merging, `mcp_*` policy gating (`audit` deny, `confirm` ask, `yolo` allow), and `/mcp` / `/mcp refresh [name]` slash commands.
- **Agent Skills Loader (`src/core/skills.c`):** Loads `.md` skills with optional YAML frontmatter (`name`, `description`) from global `Documents\NTcode\skills\` and workspace `<cwd>\.ntcode\skills\` (workspace overrides matching global names), injecting enabled skills into the system prompt with `/skills` / `/skills reload` and a starter template creator.
- **Global Providers & Models + Workspace Toggle Split:** Global `config.json` now stores named `providers[]` (`name`, `base_url`, `api_key`, `models[]`), `subagent_provider`/`subagent_model`, and `mcp_servers[]`; `.ntcode\workspace.json` stores `disabled_tools[]`, `disabled_mcp_servers[]`, and `disabled_skills[]` while strictly ignoring any secret/provider/MCP definitions.
- **Split Capabilities Sidebar (`--gui`):** Draggable horizontal splitter between **Workspace** and **Capabilities** (`SysTreeView32` with `TVS_CHECKBOXES` and 8 new custom 16×16 Win2K pixel-art DIB icons `102..109`). Right-click context menus manage **Providers & Models** (*Use for Agent* / *Use for Sub-agent(s)* / Add/Edit/Remove), **Tools** (per-workspace checkboxes), **MCP Servers** (preset-enabled Add/Edit/Connect/Remove), and **Skills** (New/Open in Notepad/Reload/Remove).

### Fixed
- Escaped `&` as `&&` in the Undo / Mutations Inspector header label (`Recorded file && Registry mutations`) so Win32 does not parse `&R` as a mnemonic underline.

### Changed
- Added SSE `event:` field parsing (`sse_event_type`) to `NtHttpParser`.
- Bumped version strings, `User-Agent`, and Win32 `VS_VERSION_INFO` to `1.2.0`.

## [1.1.0] - 2026-12-28

### Added
- **Workspace Config Split (`.ntcode\workspace.json`):** Non-secret per-project overrides (`model`, `reasoning_effort`, `reasoning_history`, `approval_mode`, `trust_cwd`, `max_turns`, `extra_body`, `disabled_tools`) overlaid on top of global `Documents\NTcode\config.json` (precedence: `CLI > Env > Workspace > Global/Legacy > Defaults`). API keys and `base_url` are strictly excluded from workspace configs both on load and save. Added **File → Save Workspace Overrides...** and automatic reload on workspace switch (`/cd` or Open Workspace).
- **SQLite Session Persistence & Resume:** Backward-compatible idempotent schema migration adding `tool_call_id` and `tool_calls_json` to `messages` (gracefully skipping legacy orphan `tool` rows and synthesizing interrupted-turn responses if a session ended mid-tool). Added `--resume [session_id]`, `/sessions`, `/resume [id]`, and GUI **File → Sessions / Resume...** dialog.
- **Native Win2K Undo / Mutations Diff Inspector:** Added pure-C unified line diff engine (`src/core/diff.c`, binary/CRLF-safe with bounded LCS DP) and Registry snapshot formatter, wired into **Tools → Undo / Mutations Inspector...** with live backup-vs-disk diffs, workspace-wide session toggle, **Restore Selected**, and **Undo Entire Turn**.
- **Context Compaction (`/compact`):** Summarizes older turns via the active model while keeping the system prompt and recent turn intact, reporting before/after message and byte counts. Added GUI **Tools → Compact Conversation (`/compact`)**.

### Changed
- Bumped version strings, `User-Agent`, and Win32 `VS_VERSION_INFO` to `1.1.0`.

## [1.0.4] - 2026-12-28

### Added
- Workspace folder switcher in GUI (**File → Open Workspace Folder...** and sidebar **Open...** button via Win2K-native `SHBrowseForFolderW`), rebinding `.ntcode\ntcode.db`, resetting conversation/system prompt, refreshing the file tree, and showing the active folder name in the window title.
- `/cd <dir>` slash command (works in both Console REPL and GUI, automatically refreshing the GUI workspace tree and title bar) and `--cwd <dir>` CLI flag.

### Changed
- Bumped version strings, `User-Agent`, and Win32 `VS_VERSION_INFO` to `1.0.4`.

## [1.0.3] - 2026-12-28

Hardening, concurrency, Win2K reliability, and cross-platform build readiness update.

### Fixed
- Eliminated `SendMessageW(WM_APP_APPROVAL)` deadlock and exit race in the Win32 GUI by switching to event-synchronized `PostMessageW` (`cancel_event` / `appr_done_event`), heap-copied approval requests, `volatile LONG closing`, and a 5s `MsgWaitForMultipleObjects` shutdown pump (avoiding SQLite UAF if a worker is wedged).
- Eliminated UI/worker data races by delivering usage snapshots (`last` + `total`) in `WM_APP_USAGE` and gating `IDM_TOOLS_THINKING` behind `!g->is_busy`.
- Fixed Win32 GUI resource cleanup on early error returns, separate ownership tracking for `icon_big`/`icon_sm`, `UnregisterClassW` on wizard exit, `EM_EXSETSEL` O(1) append on `RichEdit20W`, `WM_QUIT` forwarding in modal loops, `AdjustWindowRectEx` sizing on approval/settings dialogs, `MAX_PATH * 3` UTF-8 path buffers, and `open_config_in_notepad()` / welcome tip alignment with `Documents\NTcode\config.json`.
- Cleared `api_key_from_env` when saving or explicitly setting an API key via Settings, Setup Wizard, CLI `--setup`, or `--api-key`.
- Prevented `nt_install_add_to_user_path()` from overwriting `HKCU\Environment\Path` if reading or converting the existing value fails.
- Chunked `WriteConsoleW` output to 8192 `wchar_t` slices in `console_ui.c` for reliable large writes on Win2K/XP/7.
- Dynamically resolved `GlobalMemoryStatusEx` in `os_caps.c` (with `GlobalMemoryStatus` fallback) for accurate RAM reporting on >4 GB systems without adding a static post-Win2K import.

### Changed
- Made `cmake/toolchain-win2k-i686.cmake` portable across macOS Homebrew and Linux `mingw-w64` by auto-detecting `CMAKE_FIND_ROOT_PATH` (`MINGW_SYSROOT` / `-print-sysroot` / fallbacks) and probing `-mcrtdll=msvcrt-os` and `-no-pthread`; removed duplicate flags from `CMakeLists.txt` and added `stb_image_write.h` to the dependency check.
- Added `CC ?= cc` and file target for `src/net/ca_bundle_data.c` in `Makefile`; added Linux/Intel macOS CA bundle candidates and idempotent header writes in `scripts/gen_ca_bundle.py`; cleaned up `SetFilePointerEx` note in `scripts/check_win2k_imports.py`.
- Expanded `.gitignore` and documented CLI options (including `--yolo`), config/env vars, macOS & Linux builds, and `THIRD_PARTY_LICENSES.md` in `README.md`.
- Bumped version strings and Win32 `VS_VERSION_INFO` to `1.0.3`.

## [1.0.2] - 2026-12-28

### Added
- Optional **Add NTcode folder to your user PATH** checkbox in the Win2K Setup Wizard and prompt in CLI `--setup` (writes `HKCU\Environment\Path` as `REG_EXPAND_SZ`, deduplicates case-insensitively, and broadcasts `WM_SETTINGCHANGE` so new `cmd.exe` windows pick it up immediately with zero admin required).

### Changed
- Bumped version strings, `User-Agent`, and Win32 `VS_VERSION_INFO` to `1.0.2`.

## [1.0.1] - 2026-12-28

Public-release polish update.

### Added
- Era-authentic Windows 2000 Wizard97 First-Run Setup Wizard (`ntcode.exe --gui --setup` / **File → Run Setup Wizard...**) and interactive CLI setup (`ntcode.exe --setup`), triggered automatically when no config file exists.
- Global per-user config directory resolved via `SHGetSpecialFolderPathW(CSIDL_PERSONAL)` (`My Documents\NTcode\config.json` on Win2K/XP, `Documents\NTcode\config.json` on Vista/Win7) keeping API keys out of workspaces.
- Portable exe copy to `Documents\NTcode\ntcode.exe` and Desktop `NTcode.lnk` shortcut creation via `IShellLinkW` COM.

### Changed
- Renamed `cowboy` approval mode to `yolo` across CLI, GUI, Settings, and docs (legacy `cowboy` alias retained silently for compatibility).
- Bumped version strings, `User-Agent`, and Win32 `VS_VERSION_INFO` to `1.0.1`.

## [1.0.0] - 2026-12-28

First stable release — live-verified on **Windows 2000 SP4 (build 2195)**.

### Added
- **Foundation (M0):** Single stripped `pei-i386` NT 5.0 executable (`-march=pentiumpro`, `0` SSE instructions, 10 stock Win2K SP4 DLLs), vendored `mbedTLS 3.6.3` (128 root CAs, TLS 1.3), `SQLite 3.49.1`, `PCRE2 10.45`, `yyjson 0.10.0`, dynamic `OsCaps`, and automated Win2K PE import-table gate.
- **Core Agent Harness (M1):** OpenAI-compatible `/v1/chat/completions` streaming client (`reasoning_content`/`delta.reasoning`, interleaved reasoning, `reasoning_effort`, `parallel_tool_calls`, `prompt_cache_key`, `stream_options.include_usage`, `extra_body`), `fs_read`, `fs_edit`, `fs_write`, `fs_glob`, `fs_grep`, `proc_exec` (Job Object cleanup + `.cmd` applets `rg`, `curl`, `jq`), SQLite SHA-256 `/undo` ledger, Stage-1 `ApprovalPolicy` (`audit` / `confirm` / `cowboy`), and 16-color Win32 Console UI.
- **OS Admin & Hardening (M2):** `fs_write` auto-CRLF line endings, `reg_query`/`reg_write` (WoW64-safe with unified SQLite `/undo`), `svc_manage` (SCM), and `sys_inspect` (services, dynamic `iphlpapi.dll` ports, Toolhelp32 processes, WMI WQL queries).
- **COM & Win32 UI Automation (M3):** `com_inspect` (`ITypeInfo`/TypeLib/ROT), `com_eval` (STA `IActiveScript` JScript/VBScript + modal-dialog watchdog), `win32_ui` (`list_windows`, `tree`, `menus`, `menu_cmd`, `click`, `set_text`, `focus`, `close`, `find_dialogs`), opaque reasoning suppression + `/thinking` toggle, and 15s WMI cold-start timeout.
- **Accessibility & Vision/Input (M4):** `a11y_tree` (dynamic `oleacc.dll` MSAA on Win2K/XP, `CUIAutomation` UIA on Win7+), `screen_capture` (`BitBlt` + `stb_image_write` PNG with multimodal `image_url` attachment), and `input_send` (`SendInput`).
- **Native Windows 2000 GUI (M5 & M5.1):** Reusable `NtAgentSession` engine powering both Console REPL and `--gui` (`Tahoma 8pt` `COLOR_3DFACE`, `SysTreeView32`, draggable vertical splitter, `RichEdit20W` colorized transcript, quiet token-line toggle, MSAA pane labels, `Ctrl+Enter` prompt, worker-thread `Stop` cancellation, modal approval & CRLF-safe settings dialogs, 4-part status bar, `Shell_NotifyIconW` tray icon), embedded Win2K multi-size DIB icon (`32x32` + `16x16`), `VS_VERSION_INFO` version resource, WMI `kind="wmi"` summaries, and `curl -fsS`/`-fsSL` + `jq -er` short-flag clusters.

### Fixed
- Dedicated `sse_line_buf` in `NtHttpParser` preventing `[ERROR] invalid HTTP chunk size` when HTTP chunk boundaries split SSE JSON lines mid-line.
- Initialize `NtHttpParser` before early URL/connection error returns to prevent crashing on invalid URLs or unreachable hosts.
- Immediate status-bar initial paint on GUI launch.
- Starter `ntcode.json` and `nt_config_save_file` emit CRLF line endings for Windows 2000 Notepad compatibility.
