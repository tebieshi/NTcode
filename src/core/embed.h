#ifndef NTCODE_EMBED_H
#define NTCODE_EMBED_H

#include <stddef.h>
#include <stdint.h>

#include "core/config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtEmbedVec {
    size_t dims;
    float scale;
    int8_t *data; /* heap-allocated, length = dims */
} NtEmbedVec;

typedef struct NtStaticEmbedModel NtStaticEmbedModel;

void nt_embed_vec_free(NtEmbedVec *v);
int  nt_vec_quantize_i8(const float *src, size_t dims, NtEmbedVec *out);
float nt_vec_dot_i8(const int8_t *a, float scale_a, const int8_t *b, float scale_b, size_t dims);

/* Offline Model2Vec / Potion static table ("NTE1" binary format). */
NtStaticEmbedModel *nt_static_embed_load(const char *path, char *errbuf, size_t errlen);
void nt_static_embed_free(NtStaticEmbedModel *m);
size_t nt_static_embed_dims(const NtStaticEmbedModel *m);
int nt_static_embed_text(const NtStaticEmbedModel *m, const char *text, NtEmbedVec *out);

/* Format expected mem_vecs.model_sig for current config.
 * Returns 0 on success, 1 if embeddings disabled ("none"), -1 if misconfigured. */
int nt_embed_expected_sig(const NtConfig *cfg, char *sig_out, size_t sig_cap);

/* Unified entry point: uses cfg->embed_mode ("none" | "api" | "static").
 * Returns 0 on success, 1 if embeddings disabled ("none"), -1 on error. */
int nt_embed_text(const NtConfig *cfg, NtStaticEmbedModel **static_cache,
                  const char *text, NtEmbedVec *out,
                  char *model_sig_out, size_t sig_cap,
                  char *errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_EMBED_H */
