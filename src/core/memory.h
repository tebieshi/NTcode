#ifndef NTCODE_MEMORY_H
#define NTCODE_MEMORY_H

#include <stddef.h>
#include <stdint.h>

#include "core/config.h"
#include "core/embed.h"
#include "core/store.h"
#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

struct sqlite3;

typedef struct NtMemoryHit {
    char doc_key[256];
    char source[24];      /* "session" | "note_ws" | "note_global" | "workspace" */
    char title[192];
    char session_id[48];
    char file_path[512];
    char snippet[512];
    double score;
} NtMemoryHit;

typedef struct NtMemoryStats {
    int fts_available;
    int session_docs;
    int note_ws_docs;
    int note_global_docs;
    int workspace_docs;
    int vector_docs;
    char embed_mode[16];
} NtMemoryStats;

/* Idempotently create mem_docs, mem_vecs, and mem_fts (FTS5) tables. */
int nt_memory_init_schema(struct sqlite3 *db, char *errbuf, size_t errlen);

/* Normalize a note slug to lowercase [a-z0-9-] (defaults to "note"). */
void nt_memory_sanitize_slug(const char *raw, char *out, size_t out_cap);

/* Build a safe FTS5 OR query from free-form text (max 16 unique tokens, double-quoted). */
int nt_memory_build_fts_query(const char *raw_query, NtStrBuf *out);

/* Insert or replace a memory document in mem_docs, mem_fts, and optionally mem_vecs. */
int nt_memory_upsert_doc(NtStore *store,
                         const NtConfig *cfg,
                         NtStaticEmbedModel **static_cache,
                         const char *doc_key,
                         const char *source,
                         const char *title,
                         const char *session_id,
                         const char *file_path,
                         int64_t mtime,
                         int64_t file_size,
                         const char *content,
                         char *errbuf,
                         size_t errlen);

int nt_memory_delete_doc(NtStore *store, const char *doc_key);
int nt_memory_delete_session_docs(NtStore *store, const char *session_id);
int nt_memory_purge_session_docs(NtStore *store, const char *keep_session_id);

/* Save a persistent Markdown note (YAML frontmatter, CRLF) and upsert into index. */
int nt_memory_save_note(NtStore *store,
                        const NtConfig *cfg,
                        NtStaticEmbedModel **static_cache,
                        const char *cwd,
                        const char *global_dir,
                        int is_global,
                        const char *slug,
                        const char *title,
                        const char *tags,
                        const char *content,
                        char *path_out,
                        size_t path_cap,
                        char *errbuf,
                        size_t errlen);

/* Delete a persistent note file (if present) and remove its doc from index. */
int nt_memory_forget_note(NtStore *store,
                          const char *cwd,
                          const char *global_dir,
                          int is_global,
                          const char *slug,
                          char *errbuf,
                          size_t errlen);

/* Incrementally sync <cwd>\.ntcode\memory\*.md and <global_dir>\memory\*.md. */
int nt_memory_sync_notes(NtStore *store,
                         const NtConfig *cfg,
                         NtStaticEmbedModel **static_cache,
                         const char *cwd,
                         const char *global_dir,
                         int *indexed_out);

/* Incrementally walk & chunk text files under cwd (skips binary, >256KB, ignored dirs). */
int nt_memory_sync_workspace(NtStore *store,
                             const NtConfig *cfg,
                             NtStaticEmbedModel **static_cache,
                             const char *cwd,
                             int max_files,
                             int *indexed_out);

/* Embed existing mem_docs rows missing a vector for the active embedding model.
 * Returns 0 on success, 1 if embeddings disabled ("none"), -1 on error. */
int nt_memory_backfill_vectors(NtStore *store,
                               const NtConfig *cfg,
                               NtStaticEmbedModel **static_cache,
                               int max_docs,
                               int *embedded_out,
                               char *errbuf,
                               size_t errlen);

/* Search memory using FTS5 BM25 and optional RRF hybrid vector ranking.
 * scope: NULL/""/"all" | "session" | "notes" | "workspace".
 * Caller frees *hits_out. */
int nt_memory_search(NtStore *store,
                     const NtConfig *cfg,
                     NtStaticEmbedModel **static_cache,
                     const char *query,
                     const char *scope,
                     size_t limit,
                     NtMemoryHit **hits_out,
                     size_t *count_out,
                     const char **mode_out,
                     char *errbuf,
                     size_t errlen);

int nt_memory_stats(NtStore *store, const NtConfig *cfg, NtMemoryStats *out);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_MEMORY_H */
