#!/usr/bin/env python3
"""PE Import-Table Gate for stock Windows 2000 SP4 (NT 5.0, x86)."""

from __future__ import annotations

import argparse
import fnmatch
import os
import re
import subprocess
import sys

OBJDUMP = os.environ.get("OBJDUMP", "i686-w64-mingw32-objdump")

ALLOWED_DLLS = {
    "kernel32.dll",
    "msvcrt.dll",
    "ws2_32.dll",
    "advapi32.dll",
    "user32.dll",
    "shell32.dll",
    "ole32.dll",
    "oleaut32.dll",
    "gdi32.dll",
    "comctl32.dll",
    "ntdll.dll",
}

FORBIDDEN_DLL_PATTERNS = [
    "api-ms-win-*",
    "ext-ms-win-*",
    "ucrtbase*.dll",
    "bcrypt*.dll",
    "libwinpthread*",
    "libgcc_s_*",
    "libstdc++*",
    "vcruntime*.dll",
    "msvcp*.dll",
    "uiautomationcore.dll",
    "msvcr7*.dll",
    "msvcr8*.dll",
    "msvcr9*.dll",
    "msvcr1*.dll",
]

# Post-Win2K symbols (XP / Server 2003 / Vista / Win7+) that must NEVER be statically imported.
FORBIDDEN_SYMBOL_PATTERNS = [
    # ws2_32.dll (XP+ / Vista+)
    "getaddrinfo",
    "freeaddrinfo",
    "getnameinfo",
    "GetAddrInfo*",
    "FreeAddrInfo*",
    "GetNameInfo*",
    "inet_pton",
    "inet_ntop",
    "InetPton*",
    "InetNtop*",
    "WSAPoll",
    # kernel32.dll (XP+ / Vista+ / Win7+)
    "GetTickCount64",
    "IsWow64Process",
    "GetNativeSystemInfo",
    "InitializeSRWLock",
    "AcquireSRWLock*",
    "ReleaseSRWLock*",
    "TryAcquireSRWLock*",
    "InitOnceExecuteOnce",
    "InitOnceBeginInitialize",
    "InitOnceComplete",
    "SleepConditionVariableCS",
    "SleepConditionVariableSRW",
    "WakeAllConditionVariable",
    "WakeConditionVariable",
    "InitializeCriticalSectionEx",
    "AddVectoredExceptionHandler",
    "RemoveVectoredExceptionHandler",
    "DecodePointer",
    "EncodePointer",
    "LCMapStringEx",
    "CompareStringEx",
    "GetLocaleInfoEx",
    "GetSystemTimePreciseAsFileTime",
    "GetFinalPathNameByHandle*",
    "CreateSymbolicLink*",
    "CancelIoEx",
    "GetFileInformationByHandleEx",
    "SetFileInformationByHandle",
    "CreateFile2",
    "K32*",
    "GetModuleHandleEx*",
    "SetDllDirectory*",
    "AttachConsole",
    "GetConsoleProcessList",
    "SetFilePointerEx",  # Exists on Win2K SP4 actually, but keep watched if needed; wait: SetFilePointerEx IS in Win2K!
    "GetSystemTimes",
    "GetLogicalProcessorInformation*",
    "FlsAlloc",
    "FlsFree",
    "FlsGetValue",
    "FlsSetValue",
    "QueryFullProcessImageName*",
    "WaitOnAddress",
    "WakeByAddress*",
    "BCrypt*",
    # advapi32.dll (Vista+)
    "RegGetValue*",
    "RegDeleteTree*",
    "RegCopyTree*",
    "EventRegister",
    "EventWrite*",
    "EventUnregister",
    # user32.dll (XP+ / Vista+)
    "PrintWindow",
    # comctl32.dll (XP/Vista v6+ only)
    "TaskDialog",
    "TaskDialogIndirect",
    "SetWindowSubclass",
    "DefSubclassProc",
    "RemoveWindowSubclass",
    "LoadIconMetric",
    "LoadIconWithScaleDown",
    # iphlpapi.dll (XP SP2+ / Vista+)
    "GetExtendedTcpTable",
    "GetExtendedUdpTable",
    "GetAdaptersAddresses",
    # msvcrt.dll (XP/Vista/Win7 MSVCRT extensions absent in stock Win2K SP4 msvcrt.dll)
    "___lc_codepage_func",
    "___mb_cur_max_func",
    "___mb_cur_max_l_func",
    "_vscprintf",
    "_vscwprintf",
    "_snprintf_s",
    "_vsnprintf_s",
    "_snwprintf_s",
    "_vsnwprintf_s",
    "_time64",
    "_gmtime64",
    "_gmtime64_s",
    "_localtime64",
    "_localtime64_s",
    "_mktime64",
    "_stat64",
    "_fstat64",
    "_wstat64",
    "_stat64i32",
    "_fstat64i32",
    "_wstat64i32",
    "_aligned_malloc",
    "_aligned_free",
    "_aligned_realloc",
    "_get_output_format",
    "_set_output_format",
    "_configthreadlocale",
    "_set_invalid_parameter_handler",
    "_invoke_watson",
    "strcpy_s",
    "strcat_s",
    "strncpy_s",
    "memcpy_s",
    "memmove_s",
    "strnlen",
    "wcsnlen",
    "_ftelli64",
    "_fseeki64",
]

# Remove SetFilePointerEx — it was introduced in Windows 2000 (NT 5.0).
FORBIDDEN_SYMBOL_PATTERNS.remove("SetFilePointerEx")


def parse_pe(path: str) -> tuple[str, int | None, int | None, int | None, dict[str, list[str]]]:
    out = subprocess.check_output([OBJDUMP, "-p", path], text=True, stderr=subprocess.STDOUT)

    fmt_match = re.search(r"file format\s+(\S+)", out)
    fmt = fmt_match.group(1) if fmt_match else "unknown"

    subsys = None
    maj_sub = None
    min_sub = None
    m = re.search(r"^Subsystem\s+([0-9a-fA-F]+)", out, re.MULTILINE)
    if m:
        subsys = int(m.group(1), 16)
    m = re.search(r"^MajorSubsystemVersion\s+(\d+)", out, re.MULTILINE)
    if m:
        maj_sub = int(m.group(1))
    m = re.search(r"^MinorSubsystemVersion\s+(\d+)", out, re.MULTILINE)
    if m:
        min_sub = int(m.group(1))

    imports: dict[str, list[str]] = {}
    in_import = False
    cur_dll = None
    for line in out.splitlines():
        if "The Import Tables" in line:
            in_import = True
            continue
        if in_import and (
            line.startswith("PE File Base Relocations")
            or line.startswith("There is an export")
            or line.startswith("The Debug Directory")
            or line.startswith("The TLS Directory")
            or line.startswith("The Resource Table")
        ):
            break
        if not in_import:
            continue
        dm = re.search(r"DLL Name:\s+(\S+)", line)
        if dm:
            cur_dll = dm.group(1)
            imports.setdefault(cur_dll, [])
            continue
        if cur_dll is not None and line.startswith("\t"):
            parts = line.split()
            # Expected: <vma> <ordinal> <hint> <member-name>
            if len(parts) >= 4 and parts[1] != "Ordinal":
                sym = parts[3]
                imports[cur_dll].append(sym)
            elif len(parts) == 3 and parts[1] != "none" and parts[0] != "vma:":
                imports[cur_dll].append(f"<ordinal:{parts[1]}>")

    return fmt, subsys, maj_sub, min_sub, imports


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify PE binary compatibility with Windows 2000 SP4.")
    ap.add_argument("exe", help="Path to PE executable")
    ap.add_argument("-v", "--verbose", action="store_true", help="Print every imported symbol")
    args = ap.parse_args()

    if not os.path.isfile(args.exe):
        print(f"ERROR: file not found: {args.exe}", file=sys.stderr)
        return 2

    fmt, subsys, maj_sub, min_sub, imports = parse_pe(args.exe)
    errors: list[str] = []

    if fmt != "pei-i386":
        errors.append(f"Expected PE format pei-i386, got {fmt}")
    if subsys != 3:
        errors.append(f"Expected console subsystem (3), got {subsys}")
    if (maj_sub, min_sub) != (5, 0):
        errors.append(f"Expected subsystem version 5.0, got {maj_sub}.{min_sub}")

    total_syms = sum(len(v) for v in imports.values())
    print(f"PE Check: {args.exe}")
    print(f"  Format:    {fmt}")
    print(f"  Subsystem: {subsys} (version {maj_sub}.{min_sub})")
    print(f"  DLLs:      {len(imports)} ({total_syms} imported symbols)")
    print("")

    for dll in sorted(imports, key=lambda d: d.lower()):
        syms = imports[dll]
        dll_low = dll.lower()
        print(f"  {dll:<20} {len(syms):4d} symbols")
        if args.verbose:
            for s in sorted(syms):
                print(f"      - {s}")

        is_forbidden_dll = any(fnmatch.fnmatch(dll_low, pat) for pat in FORBIDDEN_DLL_PATTERNS)
        if is_forbidden_dll:
            errors.append(f"Forbidden DLL imported: {dll}")
        elif dll_low not in ALLOWED_DLLS:
            errors.append(f"DLL outside Win2K SP4 allowlist: {dll}")

        for s in syms:
            for pat in FORBIDDEN_SYMBOL_PATTERNS:
                if fnmatch.fnmatchcase(s, pat):
                    errors.append(f"Post-Win2K symbol imported from {dll}: {s} (matched {pat})")
                    break

    if errors:
        print("\nFAIL — Win2K SP4 PE import gate errors:", file=sys.stderr)
        for e in errors:
            print(f"  [!] {e}", file=sys.stderr)
        return 1

    print("\nPASS — Clean NT 5.0 (Windows 2000 SP4) PE binary.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
