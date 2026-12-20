/* Owner: Muhammad Ehtisham. Ready queue and scheduling state machine.
 * OS concepts: CPU scheduling, bounded queues and waiting time. */
#ifndef G13_SCHEDULER_H
#define G13_SCHEDULER_H
#include <stdint.h>
#define SC_MAX_JOBS 1024
#define SC_MAX_READY 64
typedef enum { SC_NEW, SC_READY, SC_RUNNING, SC_BLOCKED, SC_COMMITTED, SC_ABORTED, SC_RESTARTED } sc_state;
typedef enum { SC_SJF, SC_RR } sc_policy;
typedef struct {
    unsigned id, burst, remaining, retries;
    sc_state state;
    uint64_t ready_since, wait_total, start_time;
} sc_job;
typedef struct {
    sc_job jobs[SC_MAX_JOBS];
    unsigned ready[SC_MAX_READY], count, jobs_count, capacity;
    int running;
    unsigned quantum, slice;
    sc_policy policy;
    uint64_t completed_wait, dispatches;
} sc_scheduler;
int sc_init(sc_scheduler *s, sc_policy policy, unsigned quantum, unsigned capacity);
int sc_submit(sc_scheduler *s, unsigned id, unsigned burst, uint64_t now);
unsigned sc_dispatch(sc_scheduler *s, uint64_t now);
int sc_tick(sc_scheduler *s, uint64_t now);
int sc_yield(sc_scheduler *s, uint64_t now);
int sc_finish(sc_scheduler *s);
int sc_block(sc_scheduler *s);
int sc_unblock(sc_scheduler *s, unsigned id, uint64_t now);
int sc_abort(sc_scheduler *s, unsigned id);
int sc_restart(sc_scheduler *s, unsigned id, uint64_t now);
const sc_job *sc_get(const sc_scheduler *s, unsigned id);
double sc_average_wait(const sc_scheduler *s);
#endif
