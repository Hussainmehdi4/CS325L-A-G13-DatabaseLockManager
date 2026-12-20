/* Owner: Muhammad Ehtisham. Single-threaded scheduler core.
 * OS concepts: bounded ready queue, SJF and round robin. */
#include "scheduler.h"
#include <string.h>
static int index_of(const sc_scheduler *s, unsigned id) {
    for (unsigned i = 0; i < s->jobs_count; ++i) if (s->jobs[i].id == id) return (int)i;
    return -1;
}
const sc_job *sc_get(const sc_scheduler *s, unsigned id) {
    int i = index_of(s, id);
    return i < 0 ? NULL : &s->jobs[i];
}
int sc_init(sc_scheduler *s, sc_policy policy, unsigned quantum, unsigned capacity) {
    if ((policy != SC_SJF && policy != SC_RR) || !quantum || !capacity || capacity > SC_MAX_READY) return -1;
    memset(s, 0, sizeof(*s));
    s->policy = policy; s->quantum = quantum; s->capacity = capacity; s->running = -1;
    return 0;
}
// VIVA: reserve one slot for an RR job that may need to yield.
static int external_room(const sc_scheduler *s) {
    unsigned reserve = s->policy == SC_RR && s->running >= 0 ? 1u : 0u;
    return s->count + reserve < s->capacity;
}
static int enqueue(sc_scheduler *s, unsigned i, uint64_t now) {
    if (s->count >= s->capacity) return -1;
    s->ready[s->count++] = i;
    s->jobs[i].state = SC_READY; s->jobs[i].ready_since = now;
    return 0;
}
int sc_submit(sc_scheduler *s, unsigned id, unsigned burst, uint64_t now) {
    if (!id || !burst || index_of(s, id) >= 0 || s->jobs_count >= SC_MAX_JOBS || !external_room(s)) return -1;
    unsigned i = s->jobs_count++;
    s->jobs[i] = (sc_job){.id=id, .burst=burst, .remaining=burst, .state=SC_NEW, .start_time=now};
    return enqueue(s, i, now);
}
unsigned sc_dispatch(sc_scheduler *s, uint64_t now) {
    if (s->running >= 0 || !s->count) return 0;
    unsigned pos = 0;
    if (s->policy == SC_SJF) {
        // VIVA: strict comparison preserves arrival order for equal job lengths.
        for (unsigned i = 1; i < s->count; ++i)
            if (s->jobs[s->ready[i]].remaining < s->jobs[s->ready[pos]].remaining) pos = i;
    }
    unsigned index = s->ready[pos];
    memmove(&s->ready[pos], &s->ready[pos + 1], (s->count - pos - 1) * sizeof(s->ready[0]));
    --s->count;
    sc_job *j = &s->jobs[index];
    if (now >= j->ready_since) j->wait_total += now - j->ready_since;
    j->state = SC_RUNNING; s->running = (int)index; s->slice = 0; ++s->dispatches;
    return j->id;
}
int sc_yield(sc_scheduler *s, uint64_t now) {
    if (s->running < 0 || s->count >= s->capacity) return -1;
    unsigned i = (unsigned)s->running;
    if (enqueue(s, i, now) < 0) return -1;
    s->running = -1;
    return 0;
}
int sc_finish(sc_scheduler *s) {
    if (s->running < 0) return -1;
    sc_job *j = &s->jobs[s->running];
    j->state = SC_COMMITTED;
    s->completed_wait += j->wait_total;
    s->running = -1;
    return 0;
}
/* Return 1 when the running job finishes or yields, 0 while it continues. */
int sc_tick(sc_scheduler *s, uint64_t now) {
    if (s->running < 0) return -1;
    unsigned i = (unsigned)s->running;
    sc_job *j = &s->jobs[i];
    /* Keep a slot available for a preempted job even if submissions fill the queue. */
    if (s->policy == SC_RR && s->slice + 1 >= s->quantum && j->remaining > 1 && s->count >= s->capacity) return -1;
    --j->remaining; ++s->slice;
    if (!j->remaining) {
        j->state = SC_COMMITTED; s->completed_wait += j->wait_total;
        s->running = -1; return 1;
    }
    if (s->policy == SC_RR && s->slice >= s->quantum) {
        // VIVA: preempted work goes to the tail after its complete tick.
        if (enqueue(s, i, now) < 0) return -1;
        s->running = -1; return 1;
    }
    return 0;
}
int sc_block(sc_scheduler *s) {
    if (s->running < 0) return -1;
    s->jobs[s->running].state = SC_BLOCKED; s->running = -1;
    return 0;
}
int sc_unblock(sc_scheduler *s, unsigned id, uint64_t now) {
    int i = index_of(s, id);
    if (i < 0 || s->jobs[i].state != SC_BLOCKED || !external_room(s)) return -1;
    return enqueue(s, (unsigned)i, now);
}
int sc_abort(sc_scheduler *s, unsigned id) {
    int i = index_of(s, id);
    if (i < 0) return -1;
    sc_job *j = &s->jobs[i];
    if (j->state == SC_RUNNING) s->running = -1;
    else if (j->state == SC_READY) {
        for (unsigned p = 0; p < s->count; ++p) if (s->ready[p] == (unsigned)i) {
            memmove(&s->ready[p], &s->ready[p+1], (s->count-p-1)*sizeof(s->ready[0])); --s->count; break;
        }
    } else if (j->state != SC_BLOCKED) return -1;
    j->state = SC_ABORTED;
    return 0;
}
int sc_restart(sc_scheduler *s, unsigned id, uint64_t now) {
    int i = index_of(s, id);
    if (i < 0 || s->jobs[i].state != SC_ABORTED || !external_room(s)) return -1;
    sc_job *j = &s->jobs[i];
    // VIVA: retain start_time across retries to preserve transaction age.
    j->state = SC_RESTARTED; ++j->retries; j->remaining = j->burst;
    return enqueue(s, (unsigned)i, now);
}
double sc_average_wait(const sc_scheduler *s) {
    unsigned n = 0;
    for (unsigned i = 0; i < s->jobs_count; ++i) if (s->jobs[i].state == SC_COMMITTED) ++n;
    return n ? (double)s->completed_wait / n : 0.0;
}
