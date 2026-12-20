/* Owner: Hussain Mehdi. Lock table and wait-for graph. OS concepts: locking, queues. */
#ifndef G13_LOCK_TABLE_H
#define G13_LOCK_TABLE_H
#include <stdint.h>
#define LM_RESOURCES 96
/* Capacity per resource. Transaction IDs may be any nonzero unsigned value. */
#define LM_TXNS 64
#define LM_BUCKETS 31
#define LM_TABLE_KEY UINT32_MAX
typedef enum { LM_S = 1, LM_X = 2 } lm_mode;
typedef enum { LM_DETECT, LM_WAIT_DIE } lm_policy;
typedef enum { LM_ERROR = -1, LM_GRANTED, LM_WAITING, LM_ABORT } lm_result;
typedef struct { unsigned txn; lm_mode mode; uint64_t age; } lm_holder;
typedef struct { unsigned txn; lm_mode mode; uint64_t age, seq; } lm_waiter;
typedef struct {
    int used, next;
    uint64_t rid;
    lm_holder holders[LM_TXNS];
    lm_waiter waiters[LM_TXNS];
    unsigned nh, nw;
} lm_resource;
typedef struct {
    int buckets[LM_BUCKETS];
    lm_resource resources[LM_RESOURCES];
    uint64_t sequence;
    lm_policy policy;
} lm_table;
uint64_t lm_rid(uint32_t table, uint32_t key);
int lm_compatible(lm_mode a, lm_mode b);
int lm_wait_die(uint64_t requester_age, uint64_t holder_age);
void lm_init(lm_table *table, lm_policy policy);
lm_result lm_request(lm_table *table, unsigned txn, uint64_t age, uint64_t rid, lm_mode mode);
void lm_release(lm_table *table, unsigned txn, uint64_t rid);
void lm_release_all(lm_table *table, unsigned txn);
void lm_cancel_wait(lm_table *table, unsigned txn);
int lm_holds(const lm_table *table, unsigned txn, uint64_t rid, lm_mode mode);
unsigned lm_cycle_victim(const lm_table *table);
#endif
