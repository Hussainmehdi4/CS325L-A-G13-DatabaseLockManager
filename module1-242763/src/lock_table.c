/* Owner: Hussain Mehdi. Hash-based lock table and wait-for graph.
 * OS concepts: shared/exclusive locks, FIFO waiting, deadlock detection.
 * This isolated core is called under one mutex by its future daemon. */
#include "lock_table.h"
#include <stdlib.h>
#include <string.h>

uint64_t lm_rid(uint32_t table, uint32_t key) {
    return ((uint64_t)table << 32) | key;
}
int lm_compatible(lm_mode a, lm_mode b) { return a == LM_S && b == LM_S; }
int lm_wait_die(uint64_t requester_age, uint64_t holder_age) {
    return requester_age < holder_age; // VIVA: older timestamps may wait.
}
void lm_init(lm_table *t, lm_policy policy) {
    memset(t, 0, sizeof(*t));
    for (unsigned i = 0; i < LM_BUCKETS; ++i) t->buckets[i] = -1;
    t->policy = policy;
}
static unsigned bucket(uint64_t rid) { return (unsigned)((rid ^ (rid >> 32)) % LM_BUCKETS); }
static int find(const lm_table *t, uint64_t rid) {
    for (int i = t->buckets[bucket(rid)]; i >= 0; i = t->resources[i].next)
        if (t->resources[i].rid == rid) return i;
    return -1;
}
static int create(lm_table *t, uint64_t rid) {
    int i = find(t, rid);
    if (i >= 0) return i;
    for (i = 0; i < LM_RESOURCES; ++i) {
        if (t->resources[i].used) continue;
        lm_resource *r = &t->resources[i];
        memset(r, 0, sizeof(*r));
        unsigned b = bucket(rid);
        r->used = 1; r->rid = rid; r->next = t->buckets[b]; t->buckets[b] = i;
        return i;
    }
    return -1;
}
static int overlaps(uint64_t a, uint64_t b) {
    // VIVA: the table sentinel overlaps every row in the same table.
    return (a >> 32) == (b >> 32) &&
        (a == b || (uint32_t)a == LM_TABLE_KEY || (uint32_t)b == LM_TABLE_KEY);
}
int lm_holds(const lm_table *t, unsigned txn, uint64_t rid, lm_mode mode) {
    int i = find(t, rid);
    if (i < 0) return 0;
    const lm_resource *r = &t->resources[i];
    for (unsigned h = 0; h < r->nh; ++h)
        if (r->holders[h].txn == txn && r->holders[h].mode >= mode) return 1;
    return 0;
}
/* Collect blockers from holders and earlier conflicting requests. */
static int blocked(const lm_table *t, unsigned txn, uint64_t rid, lm_mode mode,
                   uint64_t seq, uint64_t age, int *may_wait) {
    int count = 0;
    for (unsigned i = 0; i < LM_RESOURCES; ++i) {
        const lm_resource *r = &t->resources[i];
        if (!r->used || !overlaps(rid, r->rid)) continue;
        for (unsigned h = 0; h < r->nh; ++h) {
            lm_holder x = r->holders[h];
            if (x.txn == txn || lm_compatible(mode, x.mode)) continue;
            ++count;
            if (!lm_wait_die(age, x.age)) *may_wait = 0;
        }
        for (unsigned w = 0; w < r->nw; ++w) {
            lm_waiter x = r->waiters[w];
            if (x.txn == txn || x.seq >= seq || lm_compatible(mode, x.mode)) continue;
            ++count;
            if (!lm_wait_die(age, x.age)) *may_wait = 0;
        }
    }
    return count;
}
static void grant(lm_resource *r, unsigned txn, uint64_t age, lm_mode mode) {
    for (unsigned h = 0; h < r->nh; ++h) {
        if (r->holders[h].txn == txn) { r->holders[h].mode = mode; return; }
    }
    r->holders[r->nh++] = (lm_holder){txn, mode, age};
}
lm_result lm_request(lm_table *t, unsigned txn, uint64_t age, uint64_t rid, lm_mode mode) {
    if (!txn || (mode != LM_S && mode != LM_X)) return LM_ERROR;
    if (lm_holds(t, txn, rid, mode)) return LM_GRANTED;
    // VIVA: one outstanding request per transaction keeps the wait graph unambiguous.
    for (unsigned i = 0; i < LM_RESOURCES; ++i)
        for (unsigned w = 0; w < t->resources[i].nw; ++w)
            if (t->resources[i].waiters[w].txn == txn) return LM_WAITING;
    uint64_t seq = ++t->sequence;
    int may_wait = 1;
    int conflict = blocked(t, txn, rid, mode, seq, age, &may_wait);
    if (conflict && t->policy == LM_WAIT_DIE && !may_wait) return LM_ABORT;
    int i = create(t, rid);
    if (i < 0) return LM_ERROR;
    lm_resource *r = &t->resources[i];
    if (!conflict) {
        if (r->nh == LM_TXNS && !lm_holds(t, txn, rid, LM_S)) return LM_ERROR;
        grant(r, txn, age, mode); return LM_GRANTED;
    }
    if (r->nw == LM_TXNS) return LM_ERROR;
    r->waiters[r->nw++] = (lm_waiter){txn, mode, age, seq};
    return LM_WAITING;
}
static void prune(lm_table *t) {
    for (unsigned i = 0; i < LM_RESOURCES; ++i) {
        lm_resource *r = &t->resources[i];
        if (!r->used || r->nh || r->nw) continue;
        int *link = &t->buckets[bucket(r->rid)];
        while (*link >= 0 && *link != (int)i) link = &t->resources[*link].next;
        if (*link == (int)i) *link = r->next;
        r->used = 0;
    }
}
static void wake(lm_table *t) {
    for (;;) {
        int best = -1, pos = -1;
        uint64_t seq = UINT64_MAX;
        for (unsigned i = 0; i < LM_RESOURCES; ++i) {
            lm_resource *r = &t->resources[i];
            for (unsigned w = 0; w < r->nw; ++w) {
                lm_waiter x = r->waiters[w];
                int may_wait = 1;
                if (x.seq < seq && (r->nh < LM_TXNS || lm_holds(t, x.txn, r->rid, LM_S)) &&
                    !blocked(t, x.txn, r->rid, x.mode, x.seq, x.age, &may_wait)) {
                    best = (int)i; pos = (int)w; seq = x.seq;
                }
            }
        }
        if (best < 0) break;
        lm_resource *r = &t->resources[best];
        lm_waiter x = r->waiters[pos];
        grant(r, x.txn, x.age, x.mode);
        memmove(&r->waiters[pos], &r->waiters[pos + 1], (r->nw - (unsigned)pos - 1) * sizeof(x));
        --r->nw;
    }
    prune(t);
}
void lm_release(lm_table *t, unsigned txn, uint64_t rid) {
    int i = find(t, rid);
    if (i >= 0) {
        lm_resource *r = &t->resources[i];
        for (unsigned h = 0; h < r->nh; ++h) if (r->holders[h].txn == txn) {
            memmove(&r->holders[h], &r->holders[h + 1], (r->nh - h - 1) * sizeof(r->holders[0]));
            --r->nh; break;
        }
    }
    wake(t);
}
void lm_release_all(lm_table *t, unsigned txn) {
    for (unsigned i = 0; i < LM_RESOURCES; ++i) {
        lm_resource *r = &t->resources[i];
        for (unsigned h = 0; h < r->nh;) {
            if (r->holders[h].txn != txn) { ++h; continue; }
            memmove(&r->holders[h], &r->holders[h + 1], (--r->nh - h) * sizeof(r->holders[0]));
        }
        for (unsigned w = 0; w < r->nw;) {
            if (r->waiters[w].txn != txn) { ++w; continue; }
            memmove(&r->waiters[w], &r->waiters[w + 1], (--r->nw - w) * sizeof(r->waiters[0]));
        }
    }
    wake(t);
}
void lm_cancel_wait(lm_table *t, unsigned txn) {
    for (unsigned i = 0; i < LM_RESOURCES; ++i) {
        lm_resource *r = &t->resources[i];
        for (unsigned w = 0; w < r->nw;) {
            if (r->waiters[w].txn != txn) { ++w; continue; }
            memmove(&r->waiters[w], &r->waiters[w + 1], (--r->nw - w) * sizeof(r->waiters[0]));
        }
    }
    // VIVA: retain held locks until the query engine has rolled back its writes.
    wake(t);
}


typedef struct { unsigned id; uint64_t age; unsigned char color; } graph_node;
static int node_index(const graph_node *nodes, size_t n, unsigned id) {
    for (size_t i = 0; i < n; ++i) if (nodes[i].id == id) return (int)i;
    return -1;
}
static unsigned visit(size_t node, graph_node *nodes, size_t n, const unsigned char *edges,
                      size_t *stack, size_t depth) {
    nodes[node].color = 1; stack[depth++] = node;
    for (size_t next = 0; next < n; ++next) {
        if (!edges[node*n + next]) continue;
        if (nodes[next].color == 1) {
            size_t victim = next;
            // VIVA: age selects the youngest cycle member independently of its ID.
            for (size_t i = depth; i > 0; --i) {
                size_t k = stack[i-1];
                if (nodes[k].age > nodes[victim].age ||
                    (nodes[k].age == nodes[victim].age && nodes[k].id > nodes[victim].id)) victim = k;
                if (k == next) break;
            }
            return nodes[victim].id;
        }
        if (!nodes[next].color) {
            unsigned victim = visit(next, nodes, n, edges, stack, depth);
            if (victim) return victim;
        }
    }
    nodes[node].color = 2;
    return 0;
}
unsigned lm_cycle_victim(const lm_table *t) {
    size_t n = 0;
    for (unsigned i = 0; i < LM_RESOURCES; ++i) n += t->resources[i].nw;
    if (!n) return 0;
    graph_node *nodes = calloc(n, sizeof(*nodes));
    unsigned char *edges = calloc(n, n);
    size_t *stack = calloc(n, sizeof(*stack));
    if (!nodes || !edges || !stack) { free(nodes); free(edges); free(stack); return 0; }
    size_t k = 0;
    for (unsigned i = 0; i < LM_RESOURCES; ++i)
        for (unsigned w = 0; w < t->resources[i].nw; ++w) {
            lm_waiter x = t->resources[i].waiters[w];
            nodes[k++] = (graph_node){x.txn, x.age, 0};
        }
    for (unsigned i = 0; i < LM_RESOURCES; ++i) {
        const lm_resource *r = &t->resources[i];
        for (unsigned w = 0; w < r->nw; ++w) {
            lm_waiter x = r->waiters[w];
            int from = node_index(nodes, n, x.txn);
            for (unsigned j = 0; j < LM_RESOURCES; ++j) {
                const lm_resource *other = &t->resources[j];
                if (!other->used || !overlaps(r->rid, other->rid)) continue;
                for (unsigned h = 0; h < other->nh; ++h) {
                    lm_holder y = other->holders[h];
                    if (y.txn == x.txn || lm_compatible(x.mode, y.mode)) continue;
                    int to = node_index(nodes, n, y.txn);
                    if (to >= 0) edges[(size_t)from*n + (size_t)to] = 1;
                }
                for (unsigned v = 0; v < other->nw; ++v) {
                    lm_waiter y = other->waiters[v];
                    if (y.txn == x.txn || y.seq >= x.seq || lm_compatible(x.mode, y.mode)) continue;
                    int to = node_index(nodes, n, y.txn);
                    if (to >= 0) edges[(size_t)from*n + (size_t)to] = 1;
                }
            }
        }
    }
    unsigned victim = 0;
    for (size_t i = 0; i < n && !victim; ++i)
        if (!nodes[i].color) victim = visit(i, nodes, n, edges, stack, 0);
    free(stack); free(edges); free(nodes);
    return victim;
}
