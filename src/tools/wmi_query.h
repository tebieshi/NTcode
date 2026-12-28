#ifndef NTCODE_WMI_QUERY_H
#define NTCODE_WMI_QUERY_H

#ifdef __cplusplus
extern "C" {
#endif

/* Execute a WQL query (default namespace ROOT\CIMV2) and return heap-allocated JSON. */
char *nt_wmi_query_json(const char *wql, const char *ns, int max_rows);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_WMI_QUERY_H */
