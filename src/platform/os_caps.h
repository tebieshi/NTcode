#ifndef NTCODE_OS_CAPS_H
#define NTCODE_OS_CAPS_H

#include <stdio.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtOsCaps {
    uint32_t major;
    uint32_t minor;
    uint32_t build;
    uint16_t sp_major;
    uint16_t sp_minor;
    char os_name[64];

    int is_wow64;
    int is_64bit_os;
    int is_admin;
    int has_uac;
    int is_elevated;

    int has_msaa;
    int has_uia;
    int has_powershell;
    char powershell_path[260];
    int has_advfirewall;
    int has_ipsec;

    uint32_t cpu_count;
    uint32_t ram_total_mb;
    uint32_t ram_avail_mb;
} NtOsCaps;

/* Probe OS version and runtime capabilities using Win2K-safe dynamic lookups. */
void nt_os_caps_probe(NtOsCaps *caps);

/* Human-readable capability dump. */
void nt_os_caps_print(const NtOsCaps *caps, FILE *out);

/* Serialize capabilities to a heap-allocated JSON string (free()able). */
char *nt_os_caps_to_json(const NtOsCaps *caps);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_OS_CAPS_H */
