/* Owner: Hussain Mehdi. Unit tests for lock compatibility and deadlocks. */
#include "lock_table.h"
#include <assert.h>
#include <stdio.h>
static lm_table t;
static uint64_t row(unsigned key) { return lm_rid(1, key); }
int main(void) {
    assert(lm_compatible(LM_S, LM_S));
    assert(!lm_compatible(LM_S, LM_X) && !lm_compatible(LM_X, LM_S));
    assert(!lm_compatible(LM_X, LM_X));
    lm_init(&t, LM_DETECT);
    assert(lm_request(&t, 1, 1, row(1), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 2, 2, row(1), LM_X) == LM_WAITING);
    assert(!lm_cycle_victim(&t));
    lm_release(&t, 1, row(1));
    assert(lm_holds(&t, 2, row(1), LM_X));
    lm_release_all(&t, 2);
    puts("PASS: exclusive conflict and wake");
    assert(lm_request(&t, 1, 1, row(1), LM_S) == LM_GRANTED);
    assert(lm_request(&t, 2, 2, row(1), LM_S) == LM_GRANTED);
    assert(lm_request(&t, 1, 1, row(1), LM_X) == LM_WAITING);
    assert(lm_request(&t, 3, 3, row(1), LM_S) == LM_WAITING);
    lm_release_all(&t, 2);
    assert(lm_holds(&t, 1, row(1), LM_X));
    assert(!lm_holds(&t, 3, row(1), LM_S));
    assert(lm_request(&t, 1, 1, row(1), LM_S) == LM_GRANTED);
    lm_release_all(&t, 1);
    assert(lm_holds(&t, 3, row(1), LM_S));
    lm_release_all(&t, 3);
    puts("PASS: shared locks, upgrade, re-entry and FIFO fairness");
    assert(lm_request(&t, 1, 1, lm_rid(1, LM_TABLE_KEY), LM_S) == LM_GRANTED);
    assert(lm_request(&t, 2, 2, row(4), LM_X) == LM_WAITING);
    assert(lm_request(&t, 3, 3, lm_rid(2, 4), LM_X) == LM_GRANTED);
    lm_release_all(&t, 1);
    assert(lm_holds(&t, 2, row(4), LM_X));
    lm_release_all(&t, 2); lm_release_all(&t, 3);
    puts("PASS: table and row hierarchy");
    assert(lm_request(&t, 1, 1, row(1), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 2, 2, row(2), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 1, 1, row(2), LM_X) == LM_WAITING);
    assert(lm_request(&t, 2, 2, row(1), LM_X) == LM_WAITING);
    assert(lm_cycle_victim(&t) == 2);
    lm_release_all(&t, 2);
    assert(lm_holds(&t, 1, row(2), LM_X));
    lm_release_all(&t, 1);
    assert(lm_request(&t, 1, 1, row(1), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 2, 2, row(2), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 3, 3, row(3), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 1, 1, row(2), LM_X) == LM_WAITING);
    assert(lm_request(&t, 2, 2, row(3), LM_X) == LM_WAITING);
    assert(lm_request(&t, 3, 3, row(1), LM_X) == LM_WAITING);
    assert(lm_cycle_victim(&t) == 3);
    lm_release_all(&t, 3); lm_release_all(&t, 2); lm_release_all(&t, 1);
    puts("PASS: 2-node and 3-node cycles, no-cycle case");
    lm_init(&t, LM_WAIT_DIE);
    assert(lm_wait_die(1, 2) && !lm_wait_die(2, 1) && !lm_wait_die(1, 1));
    assert(lm_request(&t, 2, 20, row(1), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 1, 10, row(1), LM_X) == LM_WAITING);
    assert(lm_request(&t, 3, 30, row(1), LM_X) == LM_ABORT);
    lm_release_all(&t, 2);
    assert(lm_holds(&t, 1, row(1), LM_X));
    puts("PASS: Wait-Die older waits, younger aborts");
    lm_init(&t, LM_DETECT);
    for (unsigned id = 1000; id < 2000; ++id) {
        assert(lm_request(&t, id, id, row(1), LM_X) == LM_GRANTED);
        lm_release_all(&t, id);
    }
    for (unsigned id = 1000; id < 2000; ++id)
        assert(lm_request(&t, id, id, row(10 + (id - 1000) / 50), LM_S) == LM_GRANTED);
    for (unsigned id = 1000; id < 2000; ++id) lm_release_all(&t, id);
    /* The younger transaction has the smaller ID. */
    assert(lm_request(&t, 9000, 10, row(1), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 1001, 20, row(2), LM_X) == LM_GRANTED);
    assert(lm_request(&t, 9000, 10, row(2), LM_X) == LM_WAITING);
    assert(lm_request(&t, 1001, 20, row(1), LM_X) == LM_WAITING);
    assert(lm_cycle_victim(&t) == 1001);
    lm_release_all(&t, 1001); lm_release_all(&t, 9000);
    lm_init(&t, LM_WAIT_DIE);
    assert(lm_request(&t, 1001, 20, row(1), LM_X) == LM_GRANTED);
    /* Restarted ID 9000 retains its original age of 10. */
    assert(lm_request(&t, 9000, 10, row(1), LM_X) == LM_WAITING);
    puts("PASS: 1000 distinct IDs and timestamp-based victim/Wait-Die");
    return 0;
}
