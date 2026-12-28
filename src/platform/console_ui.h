#ifndef NTCODE_CONSOLE_UI_H
#define NTCODE_CONSOLE_UI_H

#include <stddef.h>

#include "core/config.h"
#include "net/llm_client.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum NtColor {
    NT_COL_DEFAULT = 0,
    NT_COL_DIM,
    NT_COL_BRIGHT,
    NT_COL_CYAN,
    NT_COL_YELLOW,
    NT_COL_GREEN,
    NT_COL_RED,
    NT_COL_MAGENTA
} NtColor;

typedef enum NtApprovalReply {
    NT_REPLY_YES = 0,
    NT_REPLY_NO = 1,
    NT_REPLY_ALLOW_TURN = 2,
    NT_REPLY_COWBOY = 3
} NtApprovalReply;

typedef struct NtConsoleUI {
    int is_console_out;
    int is_console_in;
    int use_color;
    int width;
    unsigned short default_attr;
    void *h_out;
    void *h_in;
} NtConsoleUI;

void nt_ui_init(NtConsoleUI *ui, int plain_ui);
int  nt_ui_width(NtConsoleUI *ui);
void nt_ui_set_title(NtConsoleUI *ui, const char *title);
void nt_ui_write(NtConsoleUI *ui, NtColor color, const char *text, size_t len);
void nt_ui_print(NtConsoleUI *ui, NtColor color, const char *text);
void nt_ui_println(NtConsoleUI *ui, NtColor color, const char *text);
void nt_ui_rule(NtConsoleUI *ui, NtColor color, char ch);
void nt_ui_banner(NtConsoleUI *ui, const char *version, const NtOsCaps *caps, const NtConfig *cfg);
void nt_ui_usage_line(NtConsoleUI *ui, const NtUsage *u);

/* Read a line of UTF-8 user input. Returns malloc'd string or NULL on EOF. */
char *nt_ui_read_line(NtConsoleUI *ui, const char *prompt);

/* Prompt user to approve a tool call: [y]es / [n]o / [a]llow turn / [c]owboy. */
NtApprovalReply nt_ui_ask_approval(NtConsoleUI *ui, const char *tool_name,
                                   const char *args_preview, const char *reason);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_CONSOLE_UI_H */
