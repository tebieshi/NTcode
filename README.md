# NTcode

Portable, zero-dependency `x86` Win32 (NT 5.0+) AI coding & legacy OS automation harness targeting **Windows 2000 SP4 through Windows 7 SP1**.

## M0 Status

Milestone 0 builds a single `ntcode.exe` (`pei-i386`, console subsystem `5.0`) cross-compiled with `i686-w64-mingw32-gcc` against `msvcrt-os` (no UCRT, no `libwinpthread-1.dll`, no `bcrypt.dll`, no SSE/SSE2 instructions) with statically linked:

- **mbedTLS 3.6 LTS** (TLS 1.2 + TLS 1.3 client over Winsock2 + `CryptGenRandom` entropy + embedded Mozilla CA bundle)
- **yyjson** (strict, fast JSON parsing and serialization)
- **PCRE2** (8-bit UTF-8 regex engine, JIT disabled for NT 5.0 cleanliness)
- **SQLite3** (amalgamation for sessions, audit trail, and undo ledger)

## Building on macOS (Apple Silicon)

Requirements: `mingw-w64`, `cmake`, `make`, `python3`, `curl`, `unzip`, `tar`.

```sh
make deps        # Fetch pinned C dependencies into third_party/
make ca-bundle   # Generate embedded CA bundle from /etc/ssl/cert.pem
make build       # Cross-compile build/ntcode.exe
make check       # Verify PE subsystem 5.0 and Win2K SP4 import allowlist
```

## Running Inside Windows 2000 / XP / Vista / 7

Copy `build/ntcode.exe` into your guest VM (e.g. UTM/QEMU) and run:

```bat
ntcode.exe --version
ntcode.exe --caps
ntcode.exe --caps --json
ntcode.exe --self-test
ntcode.exe --self-test --skip-net
ntcode.exe --self-test --tls-host example.com
```
