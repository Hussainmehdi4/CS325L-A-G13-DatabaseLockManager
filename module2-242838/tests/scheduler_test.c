/* Owner: Muhammad Ehtisham. Scheduling and state transition tests. */
#include "scheduler.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    sc_scheduler s;
    assert(!sc_init(&s, SC_SJF, 3, 5));
    assert(!sc_submit(&s, 1, 5, 0) && !sc_submit(&s, 2, 2, 0) && !sc_submit(&s, 3, 2, 0));
    assert(sc_dispatch(&s, 0) == 2);
    assert(sc_tick(&s, 1) == 0 && sc_tick(&s, 2) == 1);
    assert(sc_dispatch(&s, 2) == 3);
    assert(sc_tick(&s, 3) == 0 && sc_tick(&s, 4) == 1);
    assert(sc_dispatch(&s, 4) == 1);
    for (unsigned t = 5; t <= 9; ++t) assert(sc_tick(&s, t) == (t == 9));
    assert(sc_average_wait(&s) == 2.0);
    puts("PASS: SJF order and wait statistics");
    assert(!sc_init(&s, SC_RR, 3, 5));
    for (unsigned i = 1; i <= 5; ++i) assert(!sc_submit(&s, i, 4, 0));
    assert(sc_submit(&s, 6, 1, 0) < 0);
    uint64_t now = 0;
    for (unsigned i = 1; i <= 5; ++i) {
        assert(sc_dispatch(&s, now) == i);
        for (unsigned j = 1; j <= 3; ++j) assert(sc_tick(&s, ++now) == (j == 3));
    }
    for (unsigned i = 1; i <= 5; ++i) {
        assert(sc_dispatch(&s, now) == i); assert(sc_tick(&s, ++now) == 1);
    }
    puts("PASS: RR five jobs, quantum 3, bounded queue");
    assert(!sc_init(&s, SC_RR, 3, 4));
    assert(!sc_submit(&s, 9, 4, 10) && sc_dispatch(&s, 10) == 9);
    assert(!sc_block(&s) && sc_get(&s, 9)->state == SC_BLOCKED);
    assert(!sc_unblock(&s, 9, 12) && sc_dispatch(&s, 12) == 9);
    assert(!sc_abort(&s, 9) && !sc_restart(&s, 9, 15));
    assert(sc_get(&s, 9)->retries == 1 && sc_get(&s, 9)->start_time == 10);
    assert(sc_get(&s, 9)->state == SC_READY && sc_get(&s, 9)->remaining == 4);
    puts("PASS: block, abort and restart preserve age and count retries");
    return 0;
}
