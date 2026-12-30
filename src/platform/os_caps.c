#include "platform/os_caps.h"
#include "core/sec.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "yyjson.h"

/* Local definitions so we stay strictly under _WIN32_WINNT=0x0500 headers. */
typedef struct NtRtlOsVersionInfoExW {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    WCHAR szCSDVersion[128];
    WORD  wServicePackMajor;
    WORD  wServicePackMinor;
    WORD  wSuiteMask;
    BYTE  wProductType;
    BYTE  wReserved;
} NtRtlOsVersionInfoExW;

typedef struct NT_MEMORYSTATUSEX {
    DWORD     dwLength;
    DWORD     dwMemoryLoad;
    DWORDLONG ullTotalPhys;
    DWORDLONG ullAvailPhys;
    DWORDLONG ullTotalPageFile;
    DWORDLONG ullAvailPageFile;
    DWORDLONG ullTotalVirtual;
    DWORDLONG ullAvailVirtual;
    DWORDLONG ullAvailExtendedVirtual;
} NT_MEMORYSTATUSEX;

typedef LONG (WINAPI *PFN_RtlGetVersion)(NtRtlOsVersionInfoExW *);
typedef BOOL (WINAPI *PFN_IsWow64Process)(HANDLE, PBOOL);
typedef VOID (WINAPI *PFN_GetNativeSystemInfo)(LPSYSTEM_INFO);
typedef BOOL (WINAPI *PFN_GlobalMemoryStatusEx)(NT_MEMORYSTATUSEX *);

#ifndef PROCESSOR_ARCHITECTURE_AMD64
#define PROCESSOR_ARCHITECTURE_AMD64 9
#endif
#ifndef PROCESSOR_ARCHITECTURE_ARM64
#define PROCESSOR_ARCHITECTURE_ARM64 12
#endif

#define NT_TOKEN_ELEVATION_CLASS 20
typedef struct NtTokenElevation {
    DWORD TokenIsElevated;
} NtTokenElevation;

static void detect_os_version(NtOsCaps *caps) {
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    PFN_RtlGetVersion pRtlGetVersion = ntdll
        ? (PFN_RtlGetVersion)(void *)GetProcAddress(ntdll, "RtlGetVersion")
        : NULL;

    NtRtlOsVersionInfoExW vi;
    memset(&vi, 0, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);

    if (pRtlGetVersion && pRtlGetVersion(&vi) == 0) {
        caps->major = vi.dwMajorVersion;
        caps->minor = vi.dwMinorVersion;
        caps->build = vi.dwBuildNumber;
        caps->sp_major = vi.wServicePackMajor;
        caps->sp_minor = vi.wServicePackMinor;
    } else {
        OSVERSIONINFOEXW osvi;
        memset(&osvi, 0, sizeof(osvi));
        osvi.dwOSVersionInfoSize = sizeof(osvi);
        if (GetVersionExW((LPOSVERSIONINFOW)&osvi)) {
            caps->major = osvi.dwMajorVersion;
            caps->minor = osvi.dwMinorVersion;
            caps->build = osvi.dwBuildNumber;
            caps->sp_major = osvi.wServicePackMajor;
            caps->sp_minor = osvi.wServicePackMinor;
        } else {
            OSVERSIONINFOW basic;
            memset(&basic, 0, sizeof(basic));
            basic.dwOSVersionInfoSize = sizeof(basic);
            if (GetVersionExW(&basic)) {
                caps->major = basic.dwMajorVersion;
                caps->minor = basic.dwMinorVersion;
                caps->build = basic.dwBuildNumber;
            }
        }
    }

    const char *label = "Windows NT (Unknown)";
    if (caps->major == 5 && caps->minor == 0) label = "Windows 2000";
    else if (caps->major == 5 && caps->minor == 1) label = "Windows XP";
    else if (caps->major == 5 && caps->minor == 2) label = "Windows Server 2003 / XP x64";
    else if (caps->major == 6 && caps->minor == 0) label = "Windows Vista / Server 2008";
    else if (caps->major == 6 && caps->minor == 1) label = "Windows 7 / Server 2008 R2";
    else if (caps->major == 6 && caps->minor == 2) label = "Windows 8 / Server 2012";
    else if (caps->major == 6 && caps->minor == 3) label = "Windows 8.1 / Server 2012 R2";
    else if (caps->major >= 10) label = (caps->build >= 22000) ? "Windows 11" : "Windows 10";

    if (caps->sp_major > 0) {
        snprintf(caps->os_name, sizeof(caps->os_name), "%s SP%u", label, (unsigned)caps->sp_major);
    } else {
        snprintf(caps->os_name, sizeof(caps->os_name), "%s", label);
    }
}

static int probe_admin_membership(void) {
    BOOL is_admin = FALSE;
    SID_IDENTIFIER_AUTHORITY nt_auth = SECURITY_NT_AUTHORITY;
    PSID admin_group = NULL;

    if (AllocateAndInitializeSid(
            &nt_auth, 2,
            SECURITY_BUILTIN_DOMAIN_RID,
            DOMAIN_ALIAS_RID_ADMINS,
            0, 0, 0, 0, 0, 0,
            &admin_group)) {
        if (!CheckTokenMembership(NULL, admin_group, &is_admin)) {
            is_admin = FALSE;
        }
        FreeSid(admin_group);
    }
    return is_admin ? 1 : 0;
}

static int probe_token_elevation(void) {
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return 0;
    }
    NtTokenElevation elev;
    memset(&elev, 0, sizeof(elev));
    DWORD ret_len = 0;
    int result = 0;
    if (GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)NT_TOKEN_ELEVATION_CLASS,
                            &elev, sizeof(elev), &ret_len)) {
        result = elev.TokenIsElevated ? 1 : 0;
    }
    CloseHandle(token);
    return result;
}

static int probe_dll_present(const wchar_t *dll_name) {
    HMODULE mod = nt_sec_load_system_dll(dll_name);
    if (mod) {
        FreeLibrary(mod);
        return 1;
    }
    return 0;
}

static int probe_exe_in_path(const wchar_t *exe_name) {
    wchar_t found[MAX_PATH];
    DWORD n = SearchPathW(NULL, exe_name, NULL, MAX_PATH, found, NULL);
    return (n > 0 && n < MAX_PATH) ? 1 : 0;
}

static int probe_powershell(char *path_out, size_t path_len) {
    if (path_out && path_len) path_out[0] = '\0';
    wchar_t found[MAX_PATH];
    DWORD n = SearchPathW(NULL, L"powershell.exe", NULL, MAX_PATH, found, NULL);
    if (n == 0 || n >= MAX_PATH) {
        wchar_t sysdir[MAX_PATH];
        UINT sn = GetSystemDirectoryW(sysdir, MAX_PATH);
        if (sn == 0 || sn >= MAX_PATH - 40) return 0;
        wcscpy(found, sysdir);
        wcscat(found, L"\\WindowsPowerShell\\v1.0\\powershell.exe");
        DWORD attr = GetFileAttributesW(found);
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return 0;
        }
    }
    if (path_out && path_len) {
        if (WideCharToMultiByte(CP_UTF8, 0, found, -1, path_out, (int)path_len, NULL, NULL) <= 0) {
            path_out[0] = '\0';
        }
    }
    return 1;
}

void nt_os_caps_probe(NtOsCaps *caps) {
    if (!caps) return;
    memset(caps, 0, sizeof(*caps));

    detect_os_version(caps);

    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    if (k32) {
        PFN_IsWow64Process pIsWow64 =
            (PFN_IsWow64Process)(void *)GetProcAddress(k32, "IsWow64Process");
        if (pIsWow64) {
            BOOL wow = FALSE;
            if (pIsWow64(GetCurrentProcess(), &wow)) {
                caps->is_wow64 = wow ? 1 : 0;
            }
        }

        PFN_GetNativeSystemInfo pGetNativeSysInfo =
            (PFN_GetNativeSystemInfo)(void *)GetProcAddress(k32, "GetNativeSystemInfo");
        SYSTEM_INFO si;
        memset(&si, 0, sizeof(si));
        if (pGetNativeSysInfo) {
            pGetNativeSysInfo(&si);
        } else {
            GetSystemInfo(&si);
        }
        caps->cpu_count = si.dwNumberOfProcessors;
        caps->is_64bit_os = (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ||
                             si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ||
                             caps->is_wow64) ? 1 : 0;
    } else {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        caps->cpu_count = si.dwNumberOfProcessors;
    }

    PFN_GlobalMemoryStatusEx pGlobalMemoryStatusEx = k32
        ? (PFN_GlobalMemoryStatusEx)(void *)GetProcAddress(k32, "GlobalMemoryStatusEx")
        : NULL;
    NT_MEMORYSTATUSEX mse;
    memset(&mse, 0, sizeof(mse));
    mse.dwLength = sizeof(mse);
    if (pGlobalMemoryStatusEx && pGlobalMemoryStatusEx(&mse)) {
        caps->ram_total_mb = (uint32_t)(mse.ullTotalPhys / (1024u * 1024u));
        caps->ram_avail_mb = (uint32_t)(mse.ullAvailPhys / (1024u * 1024u));
    } else {
        MEMORYSTATUS ms;
        memset(&ms, 0, sizeof(ms));
        ms.dwLength = sizeof(ms);
        GlobalMemoryStatus(&ms);
        caps->ram_total_mb = (uint32_t)(ms.dwTotalPhys / (1024u * 1024u));
        caps->ram_avail_mb = (uint32_t)(ms.dwAvailPhys / (1024u * 1024u));
    }

    caps->has_uac = (caps->major >= 6) ? 1 : 0;
    caps->is_admin = probe_admin_membership();
    if (caps->has_uac) {
        caps->is_elevated = probe_token_elevation();
    } else {
        caps->is_elevated = caps->is_admin;
    }

    caps->has_msaa = probe_dll_present(L"oleacc.dll");
    caps->has_uia = probe_dll_present(L"uiautomationcore.dll");
    caps->has_powershell = probe_powershell(caps->powershell_path, sizeof(caps->powershell_path));
    caps->has_advfirewall = (caps->major >= 6) ? 1 : 0;
    caps->has_ipsec = (caps->major >= 5) ? probe_exe_in_path(L"ipseccmd.exe") || (caps->major == 5 && caps->minor == 0) : 0;
}

void nt_os_caps_print(const NtOsCaps *caps, FILE *out) {
    if (!caps || !out) return;
    fprintf(out, "OS:           %s (NT %u.%u build %u)\n",
            caps->os_name, caps->major, caps->minor, caps->build);
    fprintf(out, "Arch:         %s (WoW64: %s)\n",
            caps->is_64bit_os ? "64-bit" : "32-bit",
            caps->is_wow64 ? "yes" : "no");
    fprintf(out, "CPUs / RAM:   %u CPU(s), %u MB total (%u MB free)\n",
            caps->cpu_count, caps->ram_total_mb, caps->ram_avail_mb);
    fprintf(out, "Privilege:    admin=%s, uac=%s, elevated=%s\n",
            caps->is_admin ? "yes" : "no",
            caps->has_uac ? "yes" : "no",
            caps->is_elevated ? "yes" : "no");
    fprintf(out, "Automation:   MSAA=%s, UIA=%s, PowerShell=%s\n",
            caps->has_msaa ? "yes" : "no",
            caps->has_uia ? "yes" : "no",
            caps->has_powershell ? "yes" : "no");
    fprintf(out, "Firewall:     IPSec=%s, AdvFirewall=%s\n",
            caps->has_ipsec ? "yes" : "no",
            caps->has_advfirewall ? "yes" : "no");
}

char *nt_os_caps_to_json(const NtOsCaps *caps) {
    if (!caps) return NULL;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return NULL;

    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    yyjson_mut_obj_add_str(doc, root, "os_name", caps->os_name);
    yyjson_mut_obj_add_uint(doc, root, "major", caps->major);
    yyjson_mut_obj_add_uint(doc, root, "minor", caps->minor);
    yyjson_mut_obj_add_uint(doc, root, "build", caps->build);
    yyjson_mut_obj_add_uint(doc, root, "sp_major", caps->sp_major);
    yyjson_mut_obj_add_uint(doc, root, "sp_minor", caps->sp_minor);
    yyjson_mut_obj_add_bool(doc, root, "is_wow64", caps->is_wow64 != 0);
    yyjson_mut_obj_add_bool(doc, root, "is_64bit_os", caps->is_64bit_os != 0);
    yyjson_mut_obj_add_bool(doc, root, "is_admin", caps->is_admin != 0);
    yyjson_mut_obj_add_bool(doc, root, "has_uac", caps->has_uac != 0);
    yyjson_mut_obj_add_bool(doc, root, "is_elevated", caps->is_elevated != 0);
    yyjson_mut_obj_add_bool(doc, root, "has_msaa", caps->has_msaa != 0);
    yyjson_mut_obj_add_bool(doc, root, "has_uia", caps->has_uia != 0);
    yyjson_mut_obj_add_bool(doc, root, "has_powershell", caps->has_powershell != 0);
    yyjson_mut_obj_add_bool(doc, root, "has_advfirewall", caps->has_advfirewall != 0);
    yyjson_mut_obj_add_bool(doc, root, "has_ipsec", caps->has_ipsec != 0);
    yyjson_mut_obj_add_uint(doc, root, "cpu_count", caps->cpu_count);
    yyjson_mut_obj_add_uint(doc, root, "ram_total_mb", caps->ram_total_mb);
    yyjson_mut_obj_add_uint(doc, root, "ram_avail_mb", caps->ram_avail_mb);

    size_t len = 0;
    char *json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    return json;
}
