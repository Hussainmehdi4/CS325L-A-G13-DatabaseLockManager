/* Headless reproducible experiments for G13 M1, M2, and M3 using real module cores.
 * Outputs CSV files with mean and sample standard deviation over 5 repetitions per point. */
#include "lock_table.h"
#include "scheduler.h"
#include "query_core.h"
#include "query_trace.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REPS 5

static uint64_t rng_state = 1;
static uint64_t xrand(void) {
    uint64_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}
static unsigned rand_range(unsigned lo, unsigned hi) {
    return lo + (unsigned)(xrand() % (hi - lo + 1));
}
static double mean_of(const double *v, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += v[i];
    return s / n;
}
static double stdev_of(const double *v, int n) {
    if (n < 2) return 0.0;
    double m = mean_of(v, n), s = 0.0;
    for (int i = 0; i < n; ++i) { double d = v[i] - m; s += d * d; }
    return sqrt(s / (n - 1));
}

/* ---------- M1: Aborted transactions (Deadlock Detection vs Wait-Die) ---------- */
typedef struct {
    unsigned id;
    uint64_t age;
    uint64_t rids[4];
    lm_mode modes[4];
    unsigned count, next;
    int waiting, done;
    uint64_t waiting_rid;
    lm_mode waiting_mode;
} sim_txn;

static double run_m1_trial(lm_policy policy, unsigned ntxns, uint64_t seed) {
    static lm_table tbl;
    static sim_txn txns[64];
    const unsigned hot_rows = 6;
    assert(ntxns <= 50);
    rng_state = seed;
    lm_init(&tbl, policy);
    for (unsigned i = 0; i < ntxns; ++i) {
        txns[i].id = i + 1;
        txns[i].age = i + 1; /* unique increasing timestamps */
        txns[i].count = rand_range(2, 4);
        txns[i].next = 0;
        txns[i].waiting = 0;
        txns[i].done = 0;
        /* Pick distinct rows from the small hot set in random order. */
        unsigned chosen[4] = {0};
        for (unsigned k = 0; k < txns[i].count; ++k) {
            unsigned row;
            int dup;
            do {
                row = rand_range(1, hot_rows);
                dup = 0;
                for (unsigned j = 0; j < k; ++j) if (chosen[j] == row) dup = 1;
            } while (dup);
            chosen[k] = row;
            txns[i].rids[k] = lm_rid(1, row);
            txns[i].modes[k] = (xrand() % 100 < 75) ? LM_X : LM_S;
        }
    }

    unsigned aborts = 0;
    unsigned completed = 0;
    unsigned steps = 0;
    const unsigned max_steps = 200000;
    while (completed < ntxns && steps++ < max_steps) {
        /* Wake any waiters whose locks are now held after previous releases. */
        for (unsigned i = 0; i < ntxns; ++i) {
            if (!txns[i].done && txns[i].waiting) {
                if (lm_holds(&tbl, txns[i].id, txns[i].waiting_rid, txns[i].waiting_mode)) {
                    txns[i].waiting = 0;
                    txns[i].next++;
                }
            }
        }
        /* Pick a runnable transaction at random to interleave lock steps. */
        unsigned runnable[64], nr = 0;
        for (unsigned i = 0; i < ntxns; ++i)
            if (!txns[i].done && !txns[i].waiting) runnable[nr++] = i;
        if (nr > 0) {
            sim_txn *t = &txns[runnable[rand_range(0, nr - 1)]];
            if (t->next >= t->count) {
                lm_release_all(&tbl, t->id);
                t->done = 1;
                completed++;
            } else {
                uint64_t rid = t->rids[t->next];
                lm_mode mode = t->modes[t->next];
                lm_result r = lm_request(&tbl, t->id, t->age, rid, mode);
                if (r == LM_GRANTED) {
                    t->next++;
                } else if (r == LM_WAITING) {
                    t->waiting = 1;
                    t->waiting_rid = rid;
                    t->waiting_mode = mode;
                } else if (r == LM_ABORT) {
                    aborts++;
                    lm_cancel_wait(&tbl, t->id);
                    lm_release_all(&tbl, t->id);
                    t->waiting = 0;
                    t->next = 0; /* retry with original timestamp */
                }
            }
        }
        /* Run deadlock detector periodically in LM_DETECT, or whenever stalled. */
        if (policy == LM_DETECT && (nr == 0 || (steps % 4 == 0))) {
            unsigned victim = lm_cycle_victim(&tbl);
            if (victim) {
                aborts++;
                lm_cancel_wait(&tbl, victim);
                lm_release_all(&tbl, victim);
                sim_txn *v = &txns[victim - 1];
                v->waiting = 0;
                v->next = 0; /* retry with original timestamp */
            }
        }
    }
    return (double)aborts;
}

static void run_m1(const char *out_path) {
    FILE *f = fopen(out_path, "w");
    assert(f);
    fprintf(f, "policy,txns,mean_aborts,stddev_aborts,repetitions\n");
    const lm_policy policies[2] = {LM_DETECT, LM_WAIT_DIE};
    const char *names[2] = {"detect", "waitdie"};
    for (int p = 0; p < 2; ++p) {
        for (unsigned n = 5; n <= 50; n += 5) {
            double vals[REPS];
            for (int r = 0; r < REPS; ++r)
                vals[r] = run_m1_trial(policies[p], n, 10000ULL + n * 31ULL + (unsigned)r * 997ULL);
            double m = mean_of(vals, REPS), sd = stdev_of(vals, REPS);
            fprintf(f, "%s,%u,%.4f,%.4f,%d\n", names[p], n, m, sd, REPS);
            printf("M1 %-7s n=%2u: mean=%.2f sd=%.2f aborts\n", names[p], n, m, sd);
        }
    }
    fclose(f);
}

/* ---------- M2: Average waiting time (SJF vs RR) ---------- */
static double run_m2_trial(sc_policy policy, unsigned ntxns, uint64_t seed) {
    static sc_scheduler s;
    unsigned bursts[128], arrivals[128];
    const unsigned quantum = 3;
    const unsigned tick_ms = 10;
    const unsigned cap = 64;
    rng_state = seed;
    for (unsigned i = 0; i < ntxns; ++i) {
        arrivals[i] = (i < 5) ? 0 : (unsigned)(i / 2);
        bursts[i] = rand_range(1, 15);
    }
    assert(sc_init(&s, policy, quantum, cap) == 0);
    unsigned next_in = 0, done = 0;
    uint64_t now = 0;
    while (done < ntxns && now < 100000) {
        while (next_in < ntxns && arrivals[next_in] <= now && s.count + 2 < cap) {
            assert(sc_submit(&s, next_in + 1, bursts[next_in], now) == 0);
            next_in++;
        }
        if (s.running < 0 && s.count > 0)
            sc_dispatch(&s, now);
        if (s.running >= 0) {
            int cur = s.running;
            int rc = sc_tick(&s, now + 1);
            assert(rc >= 0);
            if (rc == 1 && s.jobs[cur].state == SC_COMMITTED) done++;
        }
        now++;
    }
    assert(done == ntxns);
    return sc_average_wait(&s) * (double)tick_ms;
}

static void run_m2(const char *out_path) {
    FILE *f = fopen(out_path, "w");
    assert(f);
    fprintf(f, "policy,txns,mean_wait_ms,stddev_wait_ms,repetitions,quantum,tick_ms\n");
    const sc_policy policies[2] = {SC_SJF, SC_RR};
    const char *names[2] = {"sjf", "rr"};
    for (int p = 0; p < 2; ++p) {
        for (unsigned n = 10; n <= 100; n += 10) {
            double vals[REPS];
            for (int r = 0; r < REPS; ++r)
                vals[r] = run_m2_trial(policies[p], n, 20000ULL + n * 53ULL + (unsigned)r * 733ULL);
            double m = mean_of(vals, REPS), sd = stdev_of(vals, REPS);
            fprintf(f, "%s,%u,%.4f,%.4f,%d,3,10\n", names[p], n, m, sd, REPS);
            printf("M2 %-3s n=%3u: mean=%.2f ms sd=%.2f ms\n", names[p], n, m, sd);
        }
    }
    fclose(f);
}

/* ---------- M3: Buffer pool hit ratio (FIFO vs LRU) ---------- */
static double run_m3_trial(qe_policy policy, unsigned frames, uint64_t seed) {
    static qe_database db;
    const unsigned trace_len = 500;
    const unsigned hot_pages = 5;
    const unsigned scan_pages = 12;
    rng_state = seed;
    assert(qe_database_init(&db, frames, policy) == 0);
    unsigned scan_pos = 0;
    for (unsigned i = 0; i < trace_len; ++i) {
        unsigned page;
        if (xrand() % 100 < 70) {
            /* Locality phase: repeated accesses to a small hot working set. */
            page = rand_range(0, hot_pages - 1);
        } else {
            /* Looping sequential scan across more pages than small pools hold. */
            page = scan_pos % scan_pages;
            scan_pos++;
        }
        assert(qe_pin(&db.pool, page) != NULL);
        assert(qe_unpin(&db.pool, page, 0) == 0);
    }
    return 100.0 * (double)db.pool.hits / (double)(db.pool.hits + db.pool.misses);
}

static void check_m3_reference_trace(const char *out_path) {
    qe_database db;
    qe_plan plan;
    qe_result res;
    char sql[80], err[128];
    uint64_t fifo_h = 0, fifo_m = 0, lru_h = 0, lru_m = 0;
    for (int p = 0; p < 2; ++p) {
        qe_policy pol = (p == 0) ? QE_FIFO : QE_LRU;
        assert(qe_database_init(&db, 4, pol) == 0);
        for (unsigned i = 0; i < DBLM_TRACE_COUNT; ++i) {
            snprintf(sql, sizeof(sql), "SELECT * FROM accounts WHERE id = %u",
                     dblm_query_trace[i] * QE_ROWS_PER_PAGE + 1);
            assert(qe_parse(sql, &plan, err, sizeof(err)) == 0);
            assert(qe_execute(&db, &plan, &res, err, sizeof(err)) == 0);
        }
        if (p == 0) { fifo_h = db.pool.hits; fifo_m = db.pool.misses; }
        else        { lru_h  = db.pool.hits; lru_m  = db.pool.misses; }
    }
    assert(fifo_h == 8 && fifo_m == 12);
    assert(lru_h == 7 && lru_m == 13);
    FILE *f = fopen(out_path, "w");
    assert(f);
    fprintf(f, "policy,frames,queries,hits,misses,hit_ratio_pct\n");
    fprintf(f, "fifo,4,%u,%llu,%llu,%.2f\n", DBLM_TRACE_COUNT,
            (unsigned long long)fifo_h, (unsigned long long)fifo_m,
            100.0 * (double)fifo_h / DBLM_TRACE_COUNT);
    fprintf(f, "lru,4,%u,%llu,%llu,%.2f\n", DBLM_TRACE_COUNT,
            (unsigned long long)lru_h, (unsigned long long)lru_m,
            100.0 * (double)lru_h / DBLM_TRACE_COUNT);
    fclose(f);
    printf("CHECK M3 20-query 4-frame trace: FIFO %llu/%llu, LRU %llu/%llu (matches query_core_test & GUI)\n",
           (unsigned long long)fifo_h, (unsigned long long)fifo_m,
           (unsigned long long)lru_h, (unsigned long long)lru_m);
}

static void run_m3(const char *out_path, const char *ref_path) {
    FILE *f = fopen(out_path, "w");
    assert(f);
    fprintf(f, "policy,frames,mean_hit_ratio_pct,stddev_hit_ratio_pct,repetitions\n");
    const qe_policy policies[2] = {QE_FIFO, QE_LRU};
    const char *names[2] = {"fifo", "lru"};
    const unsigned sizes[5] = {2, 4, 8, 16, 32};
    for (int p = 0; p < 2; ++p) {
        for (int s = 0; s < 5; ++s) {
            double vals[REPS];
            for (int r = 0; r < REPS; ++r)
                vals[r] = run_m3_trial(policies[p], sizes[s], 30000ULL + sizes[s] * 71ULL + (unsigned)r * 613ULL);
            double m = mean_of(vals, REPS), sd = stdev_of(vals, REPS);
            fprintf(f, "%s,%u,%.4f,%.4f,%d\n", names[p], sizes[s], m, sd, REPS);
            printf("M3 %-4s frames=%2u: mean=%.2f%% sd=%.2f%%\n", names[p], sizes[s], m, sd);
        }
    }
    fclose(f);
    check_m3_reference_trace(ref_path);
}

int main(int argc, char **argv) {
    const char *dir = (argc > 1) ? argv[1] : "graphs";
    char path[512], ref[512];
    snprintf(path, sizeof(path), "%s/m1_aborts.csv", dir);
    run_m1(path);
    snprintf(path, sizeof(path), "%s/m2_waiting.csv", dir);
    run_m2(path);
    snprintf(path, sizeof(path), "%s/m3_hitratio.csv", dir);
    snprintf(ref, sizeof(ref), "%s/m3_trace_check.csv", dir);
    run_m3(path, ref);
    puts("PASS: M1, M2, M3 experiment CSVs written");
    return 0;
}
