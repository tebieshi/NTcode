#ifndef NTCODE_WIN32_UI_H
#define NTCODE_WIN32_UI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Lightweight HWND snapshot used by com_eval's modal-dialog watchdog. */
typedef struct NtDialogSnap {
    uintptr_t *hwnds;
    size_t count;
} NtDialogSnap;

void nt_win32_snap_dialogs(NtDialogSnap *snap);
void nt_win32_snap_free(NtDialogSnap *snap);

/*
 * Return a heap-allocated JSON array of newly appeared visible modal dialogs
 * not present in `baseline`, or NULL if none were found.
 */
char *nt_win32_find_new_dialogs_json(const NtDialogSnap *baseline);

/* JSON tool handler for win32_ui (caller must free() returned string). */
char *nt_tool_win32_ui(const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_WIN32_UI_H */
