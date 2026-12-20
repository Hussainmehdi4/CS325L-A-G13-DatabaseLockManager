/* Owner: Nouman Akhtar. Simulated disk and buffer frames.
 * OS concepts: pinning, dirty writeback, FIFO and LRU replacement. */
#include "query_core.h"
#include <string.h>
int qe_pool_init(qe_pool *p, qe_page *disk, unsigned size, qe_policy policy) {
    if (!p || !disk || !size || size > QE_MAX_FRAMES || (policy != QE_FIFO && policy != QE_LRU)) return -1;
    memset(p, 0, sizeof(*p));
    p->disk = disk; p->size = size; p->policy = policy;
    return 0;
}
qe_page *qe_pin(qe_pool *p, unsigned id) {
    if (!p || !p->disk || id >= QE_DISK_PAGES) return NULL;
    ++p->clock;
    int victim = -1;
    for (unsigned i = 0; i < p->size; ++i) {
        qe_frame *f = &p->frames[i];
        if (f->valid && f->page_id == (int)id) {
            ++p->hits; ++f->pins; f->touched = p->clock;
            if (p->event) p->event("HIT", id, -1);
            if (p->frame_event) p->frame_event(i, id, f->dirty, f->pins);
            return &f->page;
        }
        if (f->pins) continue;
        if (victim < 0) victim = (int)i;
        else {
            qe_frame *v = &p->frames[victim];
            uint64_t a = p->policy == QE_FIFO ? f->loaded : f->touched;
            uint64_t b = p->policy == QE_FIFO ? v->loaded : v->touched;
            if ((!f->valid && v->valid) || (f->valid == v->valid && a < b)) victim = (int)i;
        }
    }
    if (victim < 0) return NULL;
    ++p->misses;
    qe_frame *f = &p->frames[victim];
    if (p->event) {
        p->event("MISS", id, -1);
        if (f->valid) p->event("EVICT", id, f->page_id);
    }
    // VIVA: write a dirty page back before replacing its frame.
    if (f->valid && f->dirty) p->disk[f->page_id] = f->page;
    f->page = p->disk[id]; f->valid = 1; f->page_id = (int)id;
    f->pins = 1; f->dirty = 0; f->loaded = f->touched = p->clock;
    if (p->frame_event) p->frame_event((unsigned)victim, id, f->dirty, f->pins);
    return &f->page;
}
int qe_unpin(qe_pool *p, unsigned id, int dirty) {
    if (!p || id >= QE_DISK_PAGES) return -1;
    for (unsigned i = 0; i < p->size; ++i) {
        qe_frame *f = &p->frames[i];
        if (f->valid && f->page_id == (int)id && f->pins) {
            --f->pins; if (dirty) f->dirty = 1;
            if (p->frame_event) p->frame_event(i, id, f->dirty, f->pins);
            return 0;
        }
    }
    return -1;
}
void qe_flush(qe_pool *p) {
    for (unsigned i = 0; i < p->size; ++i) {
        qe_frame *f = &p->frames[i];
        if (f->valid && f->dirty) { p->disk[f->page_id] = f->page; f->dirty = 0; }
    }
}
int qe_database_init(qe_database *db, unsigned frames, qe_policy policy) {
    if (!db) return -1;
    memset(db, 0, sizeof(*db));
    if (qe_pool_init(&db->pool, db->disk, frames, policy) < 0) return -1;
    for (unsigned t = 0; t < QE_TABLES; ++t) for (unsigned k = 1; k <= 8; ++k) {
        unsigned page = t * QE_PAGES_PER_TABLE + (k-1) / QE_ROWS_PER_PAGE;
        qe_row *r = &db->disk[page].rows[(k-1) % QE_ROWS_PER_PAGE];
        r->used = 1; r->id = (int)k; r->value.number = (int64_t)(100 * t + 10 * k);
    }
    return 0;
}
