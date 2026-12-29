#include "platform/console_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "core/strbuf.h"
#include "platform/utf.h"

static WORD color_to_attr(NtColor color, WORD default_attr) {
    WORD bg = (WORD)(default_attr & 0xF0u);
    switch (color) {
        case NT_COL_DIM:     return (WORD)(bg | FOREGROUND_INTENSITY); /* dark gray */
        case NT_COL_BRIGHT:  return (WORD)(bg | FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY);
        case NT_COL_CYAN:    return (WORD)(bg | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY);
        case NT_COL_YELLOW:  return (WORD)(bg | FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY);
        case NT_COL_GREEN:   return (WORD)(bg | FOREGROUND_GREEN | FOREGROUND_INTENSITY);
        case NT_COL_RED:     return (WORD)(bg | FOREGROUND_RED | FOREGROUND_INTENSITY);
        case NT_COL_MAGENTA: return (WORD)(bg | FOREGROUND_RED | FOREGROUND_BLUE | FOREGROUND_INTENSITY);
        default:             return default_attr;
    }
}

void nt_ui_init(NtConsoleUI *ui, int plain_ui) {
    if (!ui) return;
    memset(ui, 0, sizeof(*ui));
    ui->width = 80;
    ui->default_attr = (WORD)(FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);

    HANDLE ho = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hi = GetStdHandle(STD_INPUT_HANDLE);
    ui->h_out = ho;
    ui->h_in = hi;

    DWORD mode = 0;
    if (ho && ho != INVALID_HANDLE_VALUE && GetFileType(ho) == FILE_TYPE_CHAR && GetConsoleMode(ho, &mode)) {
        ui->is_console_out = 1;
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(ho, &csbi)) {
            ui->default_attr = csbi.wAttributes;
            int w = (int)(csbi.srWindow.Right - csbi.srWindow.Left + 1);
            if (w >= 20 && w <= 400) ui->width = w;
        }
    }
    if (hi && hi != INVALID_HANDLE_VALUE && GetFileType(hi) == FILE_TYPE_CHAR && GetConsoleMode(hi, &mode)) {
        ui->is_console_in = 1;
    }
    ui->use_color = (!plain_ui && ui->is_console_out) ? 1 : 0;
}

int nt_ui_width(NtConsoleUI *ui) {
    if (ui && ui->is_console_out && ui->h_out) {
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo((HANDLE)ui->h_out, &csbi)) {
            int w = (int)(csbi.srWindow.Right - csbi.srWindow.Left + 1);
            if (w >= 20 && w <= 400) ui->width = w;
        }
    }
    return ui ? ui->width : 80;
}

void nt_ui_set_title(NtConsoleUI *ui, const char *title) {
    if (!ui || !ui->is_console_out || !title) return;
    wchar_t *wt = nt_utf8_to_utf16(title);
    if (wt) {
        SetConsoleTitleW(wt);
        free(wt);
    }
}

void nt_ui_write(NtConsoleUI *ui, NtColor color, const char *text, size_t len) {
    if (!text || len == 0) return;
    if (!ui || !ui->is_console_out) {
        fwrite(text, 1, len, stdout);
        fflush(stdout);
        return;
    }

    HANDLE ho = (HANDLE)ui->h_out;
    if (ui->use_color && color != NT_COL_DEFAULT) {
        SetConsoleTextAttribute(ho, color_to_attr(color, ui->default_attr));
    }

    wchar_t *wt = nt_utf8_to_utf16_n(text, len);
    if (wt) {
        size_t total = wcslen(wt);
        size_t off = 0;
        while (off < total) {
            DWORD chunk = (DWORD)((total - off > 8192u) ? 8192u : (total - off));
            DWORD written = 0;
            if (!WriteConsoleW(ho, wt + off, chunk, &written, NULL) || written == 0) {
                break;
            }
            off += written;
        }
        free(wt);
    } else {
        DWORD written = 0;
        WriteFile(ho, text, (DWORD)len, &written, NULL);
    }

    if (ui->use_color && color != NT_COL_DEFAULT) {
        SetConsoleTextAttribute(ho, ui->default_attr);
    }
}

void nt_ui_print(NtConsoleUI *ui, NtColor color, const char *text) {
    if (!text) return;
    nt_ui_write(ui, color, text, strlen(text));
}

void nt_ui_println(NtConsoleUI *ui, NtColor color, const char *text) {
    if (text && *text) nt_ui_write(ui, color, text, strlen(text));
    nt_ui_write(ui, NT_COL_DEFAULT, "\n", 1);
}

void nt_ui_rule(NtConsoleUI *ui, NtColor color, char ch) {
    int w = nt_ui_width(ui);
    if (w > 1) --w;
    if (w > 120) w = 120;
    char buf[128];
    memset(buf, ch, (size_t)w);
    buf[w] = '\0';
    nt_ui_println(ui, color, buf);
}

void nt_ui_banner(NtConsoleUI *ui, const char *version, const NtOsCaps *caps, const NtConfig *cfg) {
    nt_ui_rule(ui, NT_COL_CYAN, '=');
    char line[256];
    snprintf(line, sizeof(line), " NTcode %s  |  %s  |  %s",
             version, caps ? caps->os_name : "Windows",
             (caps && caps->is_admin) ? (caps->is_elevated ? "Admin" : "Admin/Unelev") : "User");
    nt_ui_println(ui, NT_COL_CYAN, line);

    snprintf(line, sizeof(line), " Model: %s  |  Mode: %s  |  Effort: %s  |  Parallel: %s",
             cfg->model,
             nt_config_mode_name(cfg->approval_mode),
             cfg->reasoning_effort[0] ? cfg->reasoning_effort : "(default)",
             cfg->parallel_tool_calls ? "on" : "off");
    nt_ui_println(ui, NT_COL_DEFAULT, line);
    nt_ui_println(ui, NT_COL_DIM, " Type /help for commands, /quit to exit.");
    nt_ui_rule(ui, NT_COL_CYAN, '=');
}

void nt_ui_usage_line(NtConsoleUI *ui, const NtUsage *u) {
    if (!u || !u->has_usage) return;
    char buf[192];
    snprintf(buf, sizeof(buf), "[tokens: in=%u (cached=%u) out=%u (reason=%u) total=%u]",
             u->prompt_tokens, u->cached_tokens,
             u->completion_tokens, u->reasoning_tokens, u->total_tokens);
    nt_ui_println(ui, NT_COL_DIM, buf);
}

char *nt_ui_read_line(NtConsoleUI *ui, const char *prompt) {
    if (prompt && *prompt) {
        nt_ui_print(ui, NT_COL_CYAN, prompt);
    }

    if (ui && ui->is_console_in && ui->h_in) {
        NtStrBuf sb;
        nt_sb_init(&sb);
        wchar_t wbuf[512];
        for (;;) {
            DWORD read = 0;
            if (!ReadConsoleW((HANDLE)ui->h_in, wbuf, 511, &read, NULL) || read == 0) {
                if (sb.len == 0) {
                    nt_sb_free(&sb);
                    return NULL;
                }
                break;
            }
            wbuf[read] = L'\0';
            char *u = nt_utf16_to_utf8(wbuf);
            if (u) {
                nt_sb_append_str(&sb, u);
                free(u);
            }
            if (sb.len > 0 && sb.data[sb.len - 1] == '\n') break;
        }
        while (sb.len > 0 && (sb.data[sb.len - 1] == '\n' || sb.data[sb.len - 1] == '\r')) {
            sb.data[--sb.len] = '\0';
        }
        return nt_sb_take(&sb);
    }

    NtStrBuf sb;
    nt_sb_init(&sb);
    char buf[512];
    for (;;) {
        if (!fgets(buf, sizeof(buf), stdin)) {
            if (sb.len == 0) {
                nt_sb_free(&sb);
                return NULL;
            }
            break;
        }
        nt_sb_append_str(&sb, buf);
        if (sb.len > 0 && sb.data[sb.len - 1] == '\n') break;
    }
    while (sb.len > 0 && (sb.data[sb.len - 1] == '\n' || sb.data[sb.len - 1] == '\r')) {
        sb.data[--sb.len] = '\0';
    }
    return nt_sb_take(&sb);
}

NtApprovalReply nt_ui_ask_approval(NtConsoleUI *ui, const char *tool_name,
                                   const char *args_preview, const char *reason) {
    nt_ui_rule(ui, NT_COL_YELLOW, '-');
    char hdr[256];
    snprintf(hdr, sizeof(hdr), "[APPROVAL] %s  (%s)", tool_name, reason ? reason : "confirm");
    nt_ui_println(ui, NT_COL_YELLOW, hdr);
    if (args_preview && *args_preview) {
        size_t l = strlen(args_preview);
        if (l > 400) l = 400;
        nt_ui_write(ui, NT_COL_DEFAULT, args_preview, l);
        if (strlen(args_preview) > 400) nt_ui_print(ui, NT_COL_DIM, " ...");
        nt_ui_println(ui, NT_COL_DEFAULT, "");
    }
    char *ans = nt_ui_read_line(ui, "Allow? [y]es / [n]o / [a]llow turn / [!] yolo: ");
    if (!ans) return NT_REPLY_NO;
    char ch = (char)tolower((unsigned char)ans[0]);
    int is_yolo = (ch == '!' || ch == 'c' || nt_stricmp(ans, "yolo") == 0 || nt_stricmp(ans, "cowboy") == 0);
    free(ans);
    if (ch == 'y') return NT_REPLY_YES;
    if (ch == 'a') return NT_REPLY_ALLOW_TURN;
    if (is_yolo) return NT_REPLY_YOLO;
    return NT_REPLY_NO;
}
