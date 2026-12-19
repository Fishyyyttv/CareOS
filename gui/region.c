/* gui/region.c -- a set of pixels as separate boxes (pure, host-tested). */
#include "region.h"

static bool cut(const blit_box_t *a, const blit_box_t *b, blit_box_t *o) {
    o->x0 = a->x0 > b->x0 ? a->x0 : b->x0; o->y0 = a->y0 > b->y0 ? a->y0 : b->y0;
    o->x1 = a->x1 < b->x1 ? a->x1 : b->x1; o->y1 = a->y1 < b->y1 ? a->y1 : b->y1;
    return o->x0 < o->x1 && o->y0 < o->y1;
}

void region_set(blit_region_t *r, blit_box_t b) {
    r->n = 0;
    if (b.x0 < b.x1 && b.y0 < b.y1) r->box[r->n++] = b;
}

void region_subtract(blit_region_t *r, blit_box_t b) {
    for (u32 i = r->n; i-- > 0; ) {              /* downwards: new pieces go to the end, already cut */
        blit_box_t a = r->box[i], c;
        if (!cut(&a, &b, &c)) continue;
        blit_box_t p[4]; u32 n = 0;
        if (a.y0 < c.y0) p[n++] = (blit_box_t){ a.x0, a.y0, a.x1, c.y0 };
        if (c.y1 < a.y1) p[n++] = (blit_box_t){ a.x0, c.y1, a.x1, a.y1 };
        if (a.x0 < c.x0) p[n++] = (blit_box_t){ a.x0, c.y0, c.x0, c.y1 };
        if (c.x1 < a.x1) p[n++] = (blit_box_t){ c.x1, c.y0, a.x1, c.y1 };
        if (!n) { r->box[i] = r->box[--r->n]; continue; }
        if (r->n + n - 1 > REGION_MAX) continue;
        r->box[i] = p[0];
        for (u32 k = 1; k < n; k++) r->box[r->n++] = p[k];
    }
}

void region_clip(blit_region_t *out, const blit_region_t *r, blit_box_t b) {
    out->n = 0;
    for (u32 i = 0; i < r->n; i++) if (cut(&r->box[i], &b, &out->box[out->n])) out->n++;
}
