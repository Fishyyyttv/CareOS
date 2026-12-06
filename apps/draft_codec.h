/* apps/draft_codec.h -- unsaved-work drafts (~/.drafts/<app>.draft). Pure;
 * host-tested by tests/host/test_draft_codec.c.
 *
 *   careos-draft 1
 *   doc <len> <path>        one per document; path may be empty (untitled)
 *   <len bytes of text>
 *   ...
 *   sum=<8 hex>             FNV-1a of everything before this line
 *
 * Text is stored raw (it may hold anything, newlines included); the length
 * prefix, not a terminator, says where it ends. A draft that does not check
 * out is ignored as a whole. */
#ifndef CAREOS_DRAFT_CODEC_H
#define CAREOS_DRAFT_CODEC_H
#include "pure.h"

#define DRAFT_DOCS_MAX 4
#define DRAFT_PATH_MAX 256

typedef struct {
    const char *path;   /* NUL-terminated; "" for untitled */
    const char *text;   /* not terminated */
    u32         len;
} draft_doc_t;

/* Bytes needed to encode docs (for sizing the buffer). */
u32  draft_size(const draft_doc_t *docs, u32 n);
/* Encode into out (cap bytes); returns the length or 0 when it does not fit. */
u32  draft_encode(const draft_doc_t *docs, u32 n, char *out, u32 cap);
/* Decode buf; doc paths are copied into paths[i], texts point into buf.
 * Returns the number of documents, or -1 when the draft is damaged. */
int  draft_decode(const char *buf, u32 len, draft_doc_t *docs, u32 max,
                  char paths[][DRAFT_PATH_MAX]);

#endif
