#ifndef NTCODE_COM_TOOLS_H
#define NTCODE_COM_TOOLS_H

#ifdef __cplusplus
extern "C" {
#endif

/* JSON tool handlers for Tier 1 COM automation (caller must free() returned string). */
char *nt_tool_com_inspect(const char *args_json);
char *nt_tool_com_eval(const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_COM_TOOLS_H */
