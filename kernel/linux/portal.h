/* CareOS kernel/linux/portal.h -- "choose a file", asked by Linux programs.
 * They ask the desktop portal on the session's message bus (D-Bus,
 * org.freedesktop.portal.FileChooser); CareOS answers there itself, so its own
 * file picker opens. The protocol and nothing else: bytes in, bytes and
 * questions out; tests/host/test_portal.c runs it on a PC. */
#ifndef CAREOS_PORTAL_H
#define CAREOS_PORTAL_H
#include "pure.h"

typedef struct {
    u32  id;
    bool save, many, folder;                                /* a name to save as; several files; a folder instead of a file */
    char title[128], accept[64], name[256];                 /* accept: the button; name: proposed, when saving */
    char at[512];                                           /* the folder to begin in, when it said one */
    char kind[64], pats[2048];                              /* "Images", and one to a line "*.png" or "image/png"; empty: any file */
} po_ask_t;
typedef struct {
    i64  (*send)(const u8 *b, u32 n);                       /* bytes taken; 0: full; < 0: gone */
    void (*ask)(const po_ask_t *a);                         /* answer some time with po_answer */
    void (*withdraw)(u32 id);                               /* the program does not want to know any more */
} po_ops_t;

void po_start(const po_ops_t *ops, u32 uid);                /* a new connection to the bus */
void po_input(const u8 *b, u32 n);
void po_run(void);                                          /* sends what did not fit before */
bool po_dead(void);
bool po_ready(void);                                        /* programs can find it now */
void po_answer(u32 id, const char *paths);                  /* absolute paths, one to a line; NULL: cancelled */
u32  po_uri(const char *path, u32 n, char *out, u32 cap);   /* its file:// address and that one's length; 0: does not fit */
bool po_fits(const char *pats, const char *name, const char *mime);     /* a file of that name and type is one of those */
#endif
