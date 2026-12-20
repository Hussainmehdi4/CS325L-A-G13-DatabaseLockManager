/* Owner: Nouman Akhtar. Parser, page replacement and table tests. */
#include "query_core.h"
#include "query_trace.h"
#include <assert.h>
#include <stdio.h>
static void trace(qe_policy policy, const unsigned *ids, unsigned n, unsigned frames,
                  uint64_t hits, uint64_t misses) {
    qe_database db;
    assert(!qe_database_init(&db, frames, policy));
    for (unsigned i = 0; i < n; ++i) {
        assert(qe_pin(&db.pool, ids[i]));
        assert(!qe_unpin(&db.pool, ids[i], 0));
    }
    printf("%s %u frames: %llu hits, %llu misses\n", policy == QE_FIFO ? "FIFO" : "LRU",
           frames, (unsigned long long)db.pool.hits, (unsigned long long)db.pool.misses);
    assert(db.pool.hits == hits && db.pool.misses == misses);
}
static void query_trace(qe_policy policy, const unsigned *pages, unsigned hits, unsigned misses) {
    qe_database db;
    qe_plan plan;
    qe_result result;
    char sql[80], error[128];
    assert(!qe_database_init(&db, 4, policy));
    for (unsigned i = 0; i < 20; ++i) {
        snprintf(sql, sizeof(sql), "SELECT * FROM accounts WHERE id = %u",
                 pages[i] * QE_ROWS_PER_PAGE + 1);
        assert(!qe_parse(sql, &plan, error, sizeof(error)));
        assert(!qe_execute(&db, &plan, &result, error, sizeof(error)));
    }
    printf("%s 20 queries: %llu hits, %llu misses\n", policy == QE_FIFO ? "FIFO" : "LRU",
           (unsigned long long)db.pool.hits, (unsigned long long)db.pool.misses);
    assert(db.pool.hits == hits && db.pool.misses == misses);
}
int main(void) {
    qe_plan q; qe_result r; qe_database db; char error[128];
    assert(!qe_parse("SELECT id, bal FROM accounts WHERE id = 1;", &q, error, sizeof(error)));
    assert(!qe_database_init(&db, 4, QE_LRU));
    assert(!qe_execute(&db, &q, &r, error, sizeof(error)) && r.count == 1 && r.rows[0].value.number == 10);
    assert(!qe_parse("INSERT INTO accounts VALUES (9, 'hello''s')", &q, error, sizeof(error)));
    assert(!qe_execute(&db, &q, &r, error, sizeof(error)));
    assert(!qe_parse("UPDATE accounts SET bal = 77 WHERE id = 9", &q, error, sizeof(error)));
    assert(!qe_execute(&db, &q, &r, error, sizeof(error)) && r.count == 1);
    assert(!qe_parse("UPDATE accounts SET bal=bal-50 WHERE id=1", &q, error, sizeof(error)));
    assert(q.set_delta && q.set_value.number == -50);
    assert(!qe_parse("UPDATE accounts SET bal = bal - 5 WHERE id = 1", &q, error, sizeof(error)));
    assert(q.set_delta && q.set_value.number == -5);
    assert(!qe_parse("DELETE FROM accounts WHERE id = 9", &q, error, sizeof(error)));
    assert(!qe_execute(&db, &q, &r, error, sizeof(error)) && r.count == 1);
    assert(qe_parse("SELECT FROM accounts", &q, error, sizeof(error)) < 0 && error[0]);
    assert(qe_parse("UPDATE accounts SET bal = 2", &q, error, sizeof(error)) < 0);
    assert(qe_parse("INSERT INTO accounts VALUES (1, 'unfinished)", &q, error, sizeof(error)) < 0);
    assert(qe_parse("DELETE FROM accounts WHERE id = 1 junk", &q, error, sizeof(error)) < 0);
    puts("PASS: SQL parsing, errors and table operations");
    unsigned ref[] = {7,0,1,2,0,3,0,4,2,3,0,3,2};
    trace(QE_FIFO, ref, 13, 3, 3, 10);
    trace(QE_LRU, ref, 13, 3, 4, 9);
    query_trace(QE_FIFO, dblm_query_trace, 8, 12);
    query_trace(QE_LRU, dblm_query_trace, 7, 13);
    assert(!qe_database_init(&db, 1, QE_FIFO));
    qe_page *p = qe_pin(&db.pool, 0);
    assert(p); p->rows[0].value.number = 999;
    assert(!qe_pin(&db.pool, 1));
    assert(!qe_unpin(&db.pool, 0, 1));
    assert(qe_pin(&db.pool, 1) && db.disk[0].rows[0].value.number == 999);
    assert(!qe_unpin(&db.pool, 1, 0));
    puts("PASS: pin protection and dirty writeback");
    return 0;
}
