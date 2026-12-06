/* apps/drafts.h -- unsaved work kept across a crash or an accidental close.
 *
 * ~/.drafts/<app>.draft holds the text of documents with unsaved changes
 * (format: apps/draft_codec.h), written atomically. The Editor writes it a
 * moment after typing stops; any app's open text is kept here when the app
 * faults (gui/appguard.c). The app reads it back when it next opens and says
 * "Restored unsaved changes". */
#ifndef CAREOS_DRAFTS_H
#define CAREOS_DRAFTS_H
#include "draft_codec.h"

struct window;

bool draft_write(const char *app, const draft_doc_t *docs, u32 n);   /* n == 0 removes the draft */
/* Read a draft: returns the document count (0 = none) and a heap block the
 * texts point into, which the caller frees with kfree. */
int  draft_read(const char *app, draft_doc_t *docs, u32 max, char paths[][DRAFT_PATH_MAX], char **hold);
void draft_clear(const char *app);
bool draft_exists(const char *app);

/* Closing a window: false means "keep it open" (the user picked Cancel). */
bool app_close_query(struct window *w);
/* After a crash: keep whatever text the window held. True if a draft was written. */
bool app_salvage(struct window *w);

/* Per-app hooks (apps/app_editor.c, apps/app_notes.c). */
bool app_editor_close_query(struct window *w);
bool app_editor_write_draft(struct window *w);
bool app_notes_salvage(struct window *w);

#endif
