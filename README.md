# NTcode

Portable, zero-dependency `x86` Win32 (NT 5.0+) AI coding & legacy OS automation harness targeting **Windows 2000 SP4 through Windows 7 SP1**.

## Milestones

- **M0 (Verified on Windows 2000 SP4 build 2195):** Single stripped `pei-i386` NT 5.0 binary with `mbedTLS 3.6.3` (`TLSv1.3 CHACHA20-POLY1305-SHA256` verified against 128 root CAs), `SQLite 3.49.1`, `PCRE2 10.45`, `yyjson 0.10.0`, dynamic `OsCaps`, and automated Win2K PE import-table gate.
- **M1:** OpenAI-compatible `/v1/chat/completions` streaming agent (with `reasoning_content` interleaved reasoning, `reasoning_effort`, `parallel_tool_calls`, `prompt_cache_key`, `stream_options.include_usage`, and `extra_body`), 6 built-in tools (`fs_read`, `fs_edit`, `fs_write`, `fs_glob`, `fs_grep`, `proc_exec`), FAT32/NTFS-safe `.cmd` applets (`rg`, `curl`, `jq`), SQLite SHA-256 `/undo` ledger, Stage-1 `ApprovalPolicy` (`audit` / `confirm` / `cowboy`), and classic 16-color Win32 Console UI.
- **M2:** Auto-CRLF `fs_write` (`line_endings: auto|crlf|lf`), `reg_query` / `reg_write` (WoW64-safe on 64-bit OS, unified SQLite `/undo` snapshots), `svc_manage` (SCM start/stop/start_type), and `sys_inspect` (services, dynamic `iphlpapi.dll` ports with PID on XP SP2+, Toolhelp32 processes, and WMI WQL queries).
- **M3:** Tier 1 COM automation (`com_inspect` via `ITypeInfo`/TypeLib/ROT, `com_eval` via STA `IActiveScript` JScript/VBScript with Win32 modal-dialog watchdog) + Tier 2 native Win32 UI (`win32_ui`: `list_windows`, `tree`, `menus`, `menu_cmd`, `click`, `set_text`, `focus`, `close`, `find_dialogs`), opaque reasoning token suppression + `/thinking` toggle, and 15s WMI cold-start timeout for Win2K `WinMgmt`.
- **M4 (Verified on Windows 2000 SP4 build 2195):** Tier 3 accessibility (`a11y_tree`: dynamic `oleacc.dll` MSAA on Win2K/XP, `CUIAutomation` UIA on Win7+) + Tier 4 vision & input (`screen_capture` via Win2K `BitBlt` + `stb_image_write` PNG with multimodal `image_url` attachment, and `input_send` via `SendInput`).
- **M5 (Verified on Windows 2000 SP4 build 2195):** Native Windows 2000 `Tahoma 8pt` Win32 GUI (`ntcode.exe --gui`) sharing the reusable `NtAgentSession` engine, with `SysTreeView32` workspace browser, `RichEdit20W` colorized streaming transcript, `Ctrl+Enter` multiline prompt, worker-thread cancellation (`Stop`), modal tool-approval & CRLF-safe settings dialogs, 4-part status bar, and `Shell_NotifyIconW` system tray icon.
- **M5.1:** Dedicated SSE line buffer fixing chunked mid-line splits (`invalid HTTP chunk size`), draggable vertical splitter, quiet transcript default (`Tools -> Show Token Lines` toggle), MSAA-accessible pane labels, immediate status-bar initial paint, embedded Win2K multi-size DIB icon (`assets/ntcode.ico`), WMI `kind="wmi"` summary fix, and `curl -fsS`/`-fsSL` + `jq -er` short-flag clusters.

## Building on macOS (Apple Silicon)

Requirements: `mingw-w64`, `cmake`, `make`, `python3`, `curl`, `unzip`, `tar`.

```sh
make deps        # Fetch pinned C dependencies into third_party/
make ca-bundle   # Generate embedded CA bundle from /etc/ssl/cert.pem
make test-host   # Run host unit tests (HTTP/SSE, LLM wire format, SQLite undo, policy)
make build       # Cross-compile build/ntcode.exe
make check       # Verify PE subsystem 5.0 and Win2K SP4 import allowlist
```

## Quickstart Inside Windows 2000 – Windows 7

```bat
ntcode.exe --init-config
notepad ntcode.json
ntcode.exe
ntcode.exe --gui
```

Pass `--keep-console` alongside `--gui` if you want to keep the launching console window attached.

Or one-shot against a local server (e.g., Ollama / llama.cpp on the host):

```bat
ntcode.exe --base-url http://192.168.64.1:11434/v1 --model qwen3:8b --mode cowboy -p "List files here"
```

### Slash Commands

- `/help` — command reference
- `/caps` — detected OS capabilities
- `/mode <audit|confirm|cowboy>` — switch approval mode
- `/model <name>` — switch model
- `/effort <none|low|medium|high|xhigh>` — set `reasoning_effort`
- `/undo` — roll back all file mutations from the last turn via SQLite SHA-256 blobs
- `/usage` — cumulative token & prompt-cache stats
- `/clear` — reset conversation history
- `/quit` — exit

### Built-in CLI Applets (also auto-shimmed onto `PATH` in `proc_exec`)

```bat
ntcode.exe --applet rg [-i] [-g *.c] <pattern> [path]
ntcode.exe --applet curl [-X METHOD] [-H "K: V"] [-d DATA] [-o FILE] [-i] [-k] <url>
ntcode.exe --applet jq [-r] [query] [file]
```
