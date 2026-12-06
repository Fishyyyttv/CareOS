/* apps/fileops.c -- incremental copy / move / delete (see fileops.h). Pure. */
#include "fileops.h"

enum { P_START = 0, P_WALK, P_DEL };

static u32 fo_len(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }
static void fo_cpy(char *d, const char *s, u32 max) {
    u32 i = 0;
    if (!max) return;
    for (; s && s[i] && i + 1 < max; i++) d[i] = s[i];
    d[i] = '\0';
}
static void fo_cat(char *d, const char *s, u32 max) { u32 n = fo_len(d); if (n < max) fo_cpy(d + n, s, max - n); }
static void fo_utoa(u32 v, char *out) {
    char t[12]; u32 n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 11);
    for (u32 i = 0; i < n; i++) out[i] = t[n - 1 - i];
    out[n] = '\0';
}

void fo_copy_name(const char *name, bool is_dir, u32 n, char *out, u32 max) {
    if (!max) return;
    if (n == 0) { fo_cpy(out, name, max); return; }
    u32 len = fo_len(name), dot = len;
    if (!is_dir)
        for (u32 i = len; i-- > 1;) if (name[i] == '.') { dot = i; break; }
    char suf[20]; fo_cpy(suf, " copy", sizeof suf);
    if (n >= 2) { char d[12]; fo_utoa(n, d); fo_cat(suf, " ", sizeof suf); fo_cat(suf, d, sizeof suf); }
    u32 sl = fo_len(suf), tail = len - dot;
    /* Keep the extension and the suffix whole; shorten the stem if needed. */
    u32 stem = dot;
    if (stem + sl + tail + 1 > max) stem = max > sl + tail + 1 ? max - sl - tail - 1 : 0;
    u32 o = 0;
    for (u32 i = 0; i < stem && o + 1 < max; i++) out[o++] = name[i];
    for (u32 i = 0; i < sl && o + 1 < max; i++) out[o++] = suf[i];
    for (u32 i = dot; i < len && o + 1 < max; i++) out[o++] = name[i];
    out[o] = '\0';
}

bool fo_free_name(const fo_fs_t *fs, fo_node dir, const char *name, bool is_dir, bool copy_first, char *out, u32 max) {
    for (u32 n = copy_first ? 1 : 0; n < 1000; n++) {
        fo_copy_name(name, is_dir, n, out, max);
        if (!fs->find(dir, out)) return true;
    }
    return false;
}

/* Items and bytes under n (n included), at most FO_DEPTH deep. */
static bool fo_count(const fo_fs_t *fs, fo_node n, u32 depth, u32 *items, u64 *bytes) {
    if (depth >= FO_DEPTH) return false;
    (*items)++;
    if (!fs->is_dir(n)) { *bytes += fs->size(n); return true; }
    u32 c = fs->count(n);
    for (u32 i = 0; i < c; i++)
        if (!fo_count(fs, fs->child(n, i), depth + 1, items, bytes)) return false;
    return true;
}

static bool fo_inside(const fo_fs_t *fs, fo_node n, fo_node anc) {
    for (fo_node p = n; p; p = fs->parent(p)) if (p == anc) return true;
    return false;
}

static void fo_fail(fo_job_t *j, const char *why, const char *name) {
    fo_cpy(j->msg, why, sizeof j->msg);
    if (name && name[0]) { fo_cat(j->msg, ": ", sizeof j->msg); fo_cat(j->msg, name, sizeof j->msg); }
    if (j->cf_dst && j->fs->valid(j->cf_dst)) j->fs->remove(j->cf_dst);
    j->cf_src = j->cf_dst = NULL;
    if (j->fs->flush && j->dest) j->fs->flush(j->dest);
    j->state = FO_FAILED;
}

bool fo_begin(fo_job_t *j, const fo_fs_t *fs, u8 op, fo_node *src, u32 nsrc, fo_node dest) {
    kmemset(j, 0, sizeof *j);
    j->fs = fs; j->op = op; j->dest = dest; j->state = FO_RUNNING;
    if (!nsrc) { fo_cpy(j->msg, "Nothing selected", sizeof j->msg); j->state = FO_FAILED; return false; }
    if (nsrc > FO_MAXSRC) nsrc = FO_MAXSRC;
    if (op != FO_DELETE && (!dest || !fs->is_dir(dest))) { fo_cpy(j->msg, "That is not a folder", sizeof j->msg); j->state = FO_FAILED; return false; }
    for (u32 i = 0; i < nsrc; i++) {
        fo_node s = src[i];
        if (!s || (fs->valid && !fs->valid(s))) continue;
        if (op != FO_DELETE && fs->is_dir(s) && fo_inside(fs, dest, s)) {
            fo_cpy(j->msg, op == FO_MOVE ? "A folder can't go inside itself" : "A folder can't be copied into itself", sizeof j->msg);
            j->state = FO_FAILED;
            return false;
        }
        if (op == FO_MOVE && fs->parent(s) == dest) continue;              /* already there */
        if (op == FO_MOVE && fs->same_store(s, dest)) { j->items_total++; }
        else if (!fo_count(fs, s, 0, &j->items_total, &j->bytes_total)) {
            fo_cpy(j->msg, "Folders nest too deeply", sizeof j->msg); j->state = FO_FAILED; return false;
        }
        j->src[j->nsrc++] = s;
    }
    if (!j->nsrc) { fo_cpy(j->msg, op == FO_MOVE ? "Already in that folder" : "Nothing to do", sizeof j->msg); j->state = FO_DONE; return false; }
    if (op == FO_DELETE) j->dest = fs->parent(j->src[0]);
    if (op != FO_DELETE) {
        j->buf = (u8 *)kmalloc(FO_BUF);
        if (!j->buf) { fo_cpy(j->msg, "Not enough memory", sizeof j->msg); j->state = FO_FAILED; return false; }
    }
    return true;
}

void fo_cancel(fo_job_t *j) { if (j) j->cancel = true; }
void fo_end(fo_job_t *j) { if (j && j->buf) { kfree(j->buf); j->buf = NULL; } }

u32 fo_percent(const fo_job_t *j) {
    if (j->state == FO_DONE) return 100;
    if (j->bytes_total) return (u32)(j->bytes_done * 100u / j->bytes_total);
    return j->items_total ? j->items_done * 100u / j->items_total : 0;
}

static bool fo_push(fo_job_t *j, fo_node s, fo_node d) {
    if (j->depth >= FO_DEPTH) return false;
    j->st[j->depth].src = s; j->st[j->depth].dst = d; j->st[j->depth].idx = 0;
    j->depth++;
    return true;
}

static bool fo_start_file(fo_job_t *j, fo_node s, fo_node dir, const char *name) {
    fo_node f = j->fs->mkfile(dir, name);
    fo_cpy(j->current, name, sizeof j->current);
    if (!f) { fo_fail(j, "Couldn't create", name); return false; }
    j->cf_src = s; j->cf_dst = f; j->cf_off = 0; j->cf_size = j->fs->size(s);
    return true;
}

/* Start copying source j->cur into dest (top level: pick a free name). */
static bool fo_start_copy(fo_job_t *j, fo_node s) {
    const fo_fs_t *fs = j->fs;
    char nm[FO_NAME];
    bool dir = fs->is_dir(s);
    if (!fo_free_name(fs, j->dest, fs->name(s), dir, fs->parent(s) == j->dest, nm, sizeof nm)) {
        fo_fail(j, "No free name for", fs->name(s)); return false;
    }
    if (dir) {
        fo_node d = fs->mkdir(j->dest, nm);
        fo_cpy(j->current, nm, sizeof j->current);
        if (!d) { fo_fail(j, "Couldn't create", nm); return false; }
        j->items_done++;
        fo_push(j, s, d);
        return true;
    }
    return fo_start_file(j, s, j->dest, nm);
}

int fo_step(fo_job_t *j, u32 budget) {
    const fo_fs_t *fs = j->fs;
    while (j->state == FO_RUNNING) {
        if (j->cancel) {
            if (j->cf_dst && fs->valid(j->cf_dst)) fs->remove(j->cf_dst);
            j->cf_src = j->cf_dst = NULL;
            if (fs->flush && j->dest) fs->flush(j->dest);
            j->state = FO_CANCELLED;
            break;
        }
        if (!budget) break;
        if (j->phase == P_START) {
            if (j->cur >= j->nsrc) {
                if (fs->flush && j->dest) fs->flush(j->dest);
                j->state = FO_DONE;
                break;
            }
            fo_node s = j->src[j->cur];
            if (!fs->valid(s)) { fo_fail(j, "It is no longer there", NULL); break; }
            fo_cpy(j->current, fs->name(s), sizeof j->current);
            if (j->op == FO_DELETE) { j->depth = 0; fo_push(j, s, NULL); j->phase = P_DEL; continue; }
            if (j->op == FO_MOVE && fs->same_store(s, j->dest)) {
                char nm[FO_NAME];
                fo_node from = fs->parent(s);
                if (!fo_free_name(fs, j->dest, fs->name(s), fs->is_dir(s), false, nm, sizeof nm)) { fo_fail(j, "No free name for", fs->name(s)); break; }
                char old[FO_NAME]; fo_cpy(old, fs->name(s), sizeof old);
                if (fs->move(s, j->dest, nm) != 0) { fo_fail(j, "Couldn't move", old); break; }
                if (j->nmoved < FO_MAXSRC) {
                    j->moved[j->nmoved] = s; j->from[j->nmoved] = from;
                    fo_cpy(j->from_name[j->nmoved], old, FO_NAME); j->nmoved++;
                }
                j->items_done++;
                j->cur++;
                budget = budget > FO_ITEM_COST ? budget - FO_ITEM_COST : 0;
                continue;
            }
            j->depth = 0;
            if (!fo_start_copy(j, s)) break;
            j->phase = P_WALK;
            budget = budget > FO_ITEM_COST ? budget - FO_ITEM_COST : 0;
            continue;
        }
        if (j->phase == P_WALK) {
            if (j->cf_src) {
                if (!fs->valid(j->cf_src) || !fs->valid(j->cf_dst)) { fo_fail(j, "It changed while copying", j->current); break; }
                u32 left = j->cf_size - j->cf_off;
                if (!left) { j->cf_src = j->cf_dst = NULL; j->items_done++; continue; }
                u32 n = left < FO_BUF ? left : FO_BUF;
                if (n > budget) n = budget < 512u ? (left < 512u ? left : 512u) : budget;
                if (fs->read(j->cf_src, j->cf_off, j->buf, n) != (int)n) { fo_fail(j, "Couldn't read", j->current); break; }
                if (fs->write(j->cf_dst, j->cf_off, j->buf, n) != (int)n) { fo_fail(j, "Couldn't write (is the disk full?)", j->current); break; }
                j->cf_off += n; j->bytes_done += n;
                budget = budget > n ? budget - n : 0;
                continue;
            }
            if (j->depth) {
                fo_frame_t *f = &j->st[j->depth - 1];
                if (!fs->valid(f->src) || !fs->valid(f->dst)) { fo_fail(j, "It changed while copying", j->current); break; }
                if (f->idx < fs->count(f->src)) {
                    fo_node c = fs->child(f->src, f->idx++);
                    const char *nm = fs->name(c);
                    budget = budget > FO_ITEM_COST ? budget - FO_ITEM_COST : 0;
                    if (fs->is_dir(c)) {
                        fo_node d = fs->mkdir(f->dst, nm);
                        fo_cpy(j->current, nm, sizeof j->current);
                        if (!d) { fo_fail(j, "Couldn't create", nm); break; }
                        j->items_done++;
                        if (!fo_push(j, c, d)) { fo_fail(j, "Folders nest too deeply", nm); break; }
                    } else if (!fo_start_file(j, c, f->dst, nm)) break;
                } else j->depth--;
                continue;
            }
            /* This source is copied. A move across stores now deletes it. */
            if (j->op == FO_MOVE) { fo_push(j, j->src[j->cur], NULL); j->phase = P_DEL; continue; }
            j->cur++;
            j->phase = P_START;
            continue;
        }
        /* P_DEL: deepest first. */
        if (!j->depth) { j->cur++; j->phase = P_START; continue; }
        fo_node n = j->st[j->depth - 1].src;
        if (!fs->valid(n)) { fo_fail(j, "It changed while deleting", NULL); break; }
        u32 c = fs->is_dir(n) ? fs->count(n) : 0;
        if (c) {
            if (!fo_push(j, fs->child(n, c - 1), NULL)) { fo_fail(j, "Folders nest too deeply", fs->name(n)); break; }
            continue;
        }
        char nm[FO_NAME]; fo_cpy(nm, fs->name(n), sizeof nm);
        fo_cpy(j->current, nm, sizeof j->current);
        if (fs->remove(n) != 0) { fo_fail(j, "Couldn't delete", nm); break; }
        j->depth--;
        if (j->op == FO_DELETE) j->items_done++;
        budget = budget > FO_ITEM_COST ? budget - FO_ITEM_COST : 0;
    }
    return j->state;
}
