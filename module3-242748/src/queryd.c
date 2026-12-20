/* Owner: Nouman Akhtar. Transactional query daemon.
 * OS concepts: worker pools, FIFOs, signals, child processes and buffer frames. */
#define _GNU_SOURCE
#include "dblm_proto.h"
#include "query_core.h"
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/wait.h>
#include <time.h>
#define WORKERS 3
#define GRANTS 64
#define TXNS 1024
#define QUEUE_SIZE 1024
#define HELD 96
typedef struct undo {
    unsigned table, id;
    qe_row before;
    struct undo *next;
} undo;
typedef struct {
    uint64_t id, generation;
    int used, active, closing, inflight;
    uint64_t held[HELD];
    unsigned nh;
    undo *changes;
} transaction;
typedef struct { int used; struct dblm_message op; uint64_t rid; } grant_slot;
typedef struct { struct dblm_message op; int stage, status; uint64_t rid; } work;
typedef struct { pid_t pid; int status; } child_event;
static qe_database db;
static transaction txns[TXNS];
/* Recent commit decisions resolve a worker dying after COMMIT was accepted. */
static struct { uint64_t id, gen; } committed[TXNS];
static unsigned commit_head;
static int was_committed(uint64_t id,uint64_t gen) {
    for (unsigned i=0;i<TXNS;++i)
        if (committed[i].id==id && committed[i].gen==gen) return 1;
    return 0;
}
static pthread_mutex_t db_mu = PTHREAD_MUTEX_INITIALIZER, q_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t grant_mu = PTHREAD_MUTEX_INITIALIZER, req_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t child_mu = PTHREAD_MUTEX_INITIALIZER, result_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t txn_changed = PTHREAD_COND_INITIALIZER, children_changed = PTHREAD_COND_INITIALIZER;
static sem_t queued, permits;
static _Atomic int stopping, degraded;
static work queue[QUEUE_SIZE];
static unsigned qhead, qcount;
static grant_slot grants[GRANTS];
static child_event children[WORKERS * 2];
static int child_pipe[2], reqfd = -1, resultfd = -1;
static char exec_path[1024];
static _Thread_local uint64_t event_txn;
static void pool_event(const char *name, unsigned page, int previous) {
    dblm_event("M3", name, event_txn, page, previous < 0 ? UINT64_MAX : (uint64_t)previous);
    if (!strcmp(name,"HIT") || !strcmp(name,"MISS"))
        dblm_event("M3","COUNTS",0,db.pool.hits,db.pool.misses);
}static void stop_handler(int sig) { (void)sig; atomic_store(&stopping, 1); }
static void child_handler(int sig) {
    (void)sig;
    int saved = errno, status;
    pid_t pid;
    // VIVA: waitpid and write are async-signal-safe. The collector handles locks.
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        child_event e = {pid, status};
        ssize_t ignored = write(child_pipe[1], &e, sizeof(e)); (void)ignored;
    }
    errno = saved;
}
static void frame_event(unsigned frame, unsigned page, int dirty, int pins) {
    // VIVA: pack the page and flags into the second event value.
    uint64_t flags = ((uint64_t)page << 32) | ((uint64_t)pins << 1) | (unsigned)dirty;
    dblm_event("M3", "FRAME", event_txn, frame, flags);
}
static void *collect_children(void *unused) {
    (void)unused;
    child_event e;
    while (read_full(child_pipe[0], &e, sizeof(e)) == sizeof(e)) {
        pthread_mutex_lock(&child_mu);
        for (unsigned i = 0; i < WORKERS * 2; ++i) if (!children[i].pid) {
            children[i] = e; break;
        }
        pthread_cond_broadcast(&children_changed); pthread_mutex_unlock(&child_mu);
    }
    return NULL;
}
static int wait_child(pid_t pid) {
    pthread_mutex_lock(&child_mu);
    for (;;) {
        for (unsigned i = 0; i < WORKERS * 2; ++i) if (children[i].pid == pid) {
            int status = children[i].status; children[i].pid = 0;
            pthread_mutex_unlock(&child_mu); return status;
        }
        pthread_cond_wait(&children_changed, &child_mu);
    }
}
static int run_executor(const qe_result *r, char *text, size_t size) {
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) < 0) return -1;
    if (pipe2(out, O_CLOEXEC) < 0) { close(in[0]); close(in[1]); return -1; }
    pid_t pid = fork();
    if (pid == 0) {
        if (dup2(in[0], STDIN_FILENO) < 0 || dup2(out[1], STDOUT_FILENO) < 0) _exit(126);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        execl(exec_path, "query_exec", (char *)NULL); _exit(127);
    }
    close(in[0]); close(out[1]);
    if (pid < 0) { close(in[1]); close(out[0]); return -1; }
    int ok = write_full(in[1], r, sizeof(*r)) == sizeof(*r);
    close(in[1]);
    size_t used = 0;
    char buf[256]; ssize_t n;
    while ((n = read(out[0], buf, sizeof(buf))) != 0) {
        if (n < 0) { if (errno == EINTR) continue; ok = 0; break; }
        size_t take = (size_t)n;
        if (take > size - 1 - used) take = size - 1 - used;
        memcpy(text + used, buf, take); used += take;
    }
    text[used] = 0; close(out[0]);
    int status = wait_child(pid);
    return ok && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}
static int send_lock(struct dblm_message m) {
    pthread_mutex_lock(&req_mu);
    if (reqfd >= 0 && !dblm_same_fifo(reqfd, FIFO_LOCK_REQ)) { close(reqfd); reqfd = -1; }
    if (atomic_load(&degraded)) { pthread_mutex_unlock(&req_mu); return -1; }
    for (unsigned tries = 0; reqfd < 0 && tries < 100 && !atomic_load(&stopping); ++tries) {
        reqfd = dblm_open_fifo(FIFO_LOCK_REQ, O_WRONLY);
        if (reqfd < 0) poll(NULL, 0, 20);
    }
    int ok = reqfd >= 0 && write_full(reqfd, &m, sizeof(m)) == sizeof(m);
    if (!ok) {
        if (reqfd >= 0) close(reqfd);
        reqfd = -1; atomic_store(&degraded, 1);
        dblm_log("queryd", "lock_req unavailable; entering degraded mode");
    }
    pthread_mutex_unlock(&req_mu); return ok ? 0 : -1;
}
static void send_result(struct dblm_message *m) {
    pthread_mutex_lock(&result_mu);
    if (resultfd >= 0 && !dblm_same_fifo(resultfd, FIFO_RESULT)) { close(resultfd); resultfd = -1; }
    for (unsigned i = 0; resultfd < 0 && i < 100 && !atomic_load(&stopping); ++i) {
        resultfd = dblm_open_fifo(FIFO_RESULT, O_WRONLY);
        if (resultfd < 0) poll(NULL, 0, 20);
    }
    if (resultfd >= 0 && write_full(resultfd, m, sizeof(*m)) != sizeof(*m)) {
        close(resultfd); resultfd = -1; dblm_log("queryd", "result peer closed");
    }
    pthread_mutex_unlock(&result_mu);
}

static int enqueue_work(work w, int internal) {
    pthread_mutex_lock(&q_mu);
    if (qcount >= (internal ? QUEUE_SIZE : 512)) { pthread_mutex_unlock(&q_mu); return -1; }
    queue[(qhead + qcount) % QUEUE_SIZE] = w; ++qcount;
    pthread_mutex_unlock(&q_mu); sem_post(&queued); return 0;
}
static transaction *find_txn(uint64_t id, uint64_t gen) {
    for (unsigned i = 0; i < TXNS; ++i)
        if (txns[i].used && txns[i].id == id && txns[i].generation == gen) return &txns[i];
    return NULL;
}
static int begin_txn(struct dblm_message m) {
    pthread_mutex_lock(&db_mu);
    if (find_txn(m.txn_id, m.generation)) { pthread_mutex_unlock(&db_mu); return -1; }
    for (unsigned i = 0; i < TXNS; ++i) if (!txns[i].used) {
        txns[i] = (transaction){.id=m.txn_id, .generation=m.generation, .used=1, .active=1};
        pthread_mutex_unlock(&db_mu); dblm_event("M3", "BEGIN", m.txn_id, m.generation, m.timestamp); return 0;
    }
    pthread_mutex_unlock(&db_mu); return -1;
}
static int finish_txn(uint64_t id, uint64_t gen, int commit) {
    unsigned nh = 0;
    pthread_mutex_lock(&db_mu);
    transaction *t = find_txn(id, gen);
    if (!t) {
        int decided=was_committed(id,gen);
        pthread_mutex_unlock(&db_mu);
        return !commit && decided ? 1 : commit ? -1 : 0;
    }
    while (t && t->closing) {
        pthread_cond_wait(&txn_changed, &db_mu);
        t = find_txn(id, gen);
    }
    if (!t) {
        int decided=was_committed(id,gen);
        pthread_mutex_unlock(&db_mu);
        return !commit && decided ? 1 : commit ? -1 : 0;
    }
    t->closing = 1; t->active = 0;
    if (!commit) {
        /* VIVA: cancel pending grants before waiting for in-flight work to drain. */
        pthread_mutex_lock(&grant_mu);
        for (unsigned i = 0; i < GRANTS; ++i) if (grants[i].used &&
            grants[i].op.txn_id == id && grants[i].op.generation == gen) {
            work w = {grants[i].op, 1, DBLM_FAILED, grants[i].rid};
            grants[i].used = 0;
            if (enqueue_work(w, 1) < 0) abort();
        }
        pthread_mutex_unlock(&grant_mu);
    }
    while (t->inflight) pthread_cond_wait(&txn_changed, &db_mu);
    event_txn = id;
    undo *u = t->changes;
    while (u) {
        undo *next = u->next;
        if (!commit) {
            qe_restore_row(&db, u->table, u->id, &u->before);
            dblm_event("M3", "ROLLBACK_ROW", id, u->table + 1, u->id);
        }
        free(u); u = next;
    }
    t->changes = NULL; nh = t->nh;
    pthread_mutex_unlock(&db_mu);
    struct dblm_message lock = {0};
    lock.magic = DBLM_MAGIC; lock.len = sizeof(lock); lock.type = DBLM_LOCK;
    lock.txn_id = id; lock.generation = gen; lock.action = DBLM_UNLOCK;
    /* VIVA: cleanup releases held locks and removes pending requests after undo. */
    lock.action = DBLM_CLEANUP; lock.rid = 0;
    int rc = send_lock(lock);
    pthread_mutex_lock(&db_mu);
    if (commit) {
        // VIVA: remember the commit point even if its acknowledgement is lost.
        committed[commit_head].id=id; committed[commit_head].gen=gen;
        commit_head=(commit_head+1)%TXNS;
    }
    memset(t, 0, sizeof(*t)); pthread_cond_broadcast(&txn_changed);
    pthread_mutex_unlock(&db_mu);
    dblm_event("M3", commit ? "COMMIT" : "ROLLBACK", id, gen, nh);
    return rc;
}
static void *demux(void *unused) {
    (void)unused;
    int fd = -1, seen = 0;
    while (!atomic_load(&stopping)) {
        if (fd >= 0 && !dblm_same_fifo(fd, FIFO_LOCK_GRANT)) { close(fd); fd = -1; seen = 0; }
        if (fd < 0) { fd = dblm_open_fifo(FIFO_LOCK_GRANT, O_RDONLY); if (fd < 0) { poll(NULL, 0, 100); continue; } }
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0) continue;
        if (p.revents & POLLIN) {
            struct dblm_message m;
            if (read_full(fd, &m, sizeof(m)) != sizeof(m) || m.magic != DBLM_MAGIC || m.type != DBLM_REPLY) continue;
            seen = 1;
            pthread_mutex_lock(&grant_mu);
            for (unsigned i = 0; i < GRANTS; ++i) {
                grant_slot *g = &grants[i];
                if (!g->used || g->op.txn_id != m.txn_id || g->op.generation != m.generation) continue;
                struct dblm_message op = g->op;
                if (m.status == DBLM_WAIT) {
                    pthread_mutex_unlock(&grant_mu);
                    op.type = DBLM_RESULT; op.status = DBLM_WAIT; send_result(&op);
                    goto next;
                }
                work w = {op, 1, m.status, g->rid}; g->used = 0;
                pthread_mutex_unlock(&grant_mu);
                if (enqueue_work(w, 1) < 0) abort();
                goto next;
            }
            pthread_mutex_unlock(&grant_mu);
        } else if ((p.revents & POLLHUP) && seen) {
            atomic_store(&degraded, 1);
            pthread_mutex_lock(&grant_mu);
            for (unsigned i = 0; i < GRANTS; ++i) if (grants[i].used) {
                work w = {grants[i].op, 1, DBLM_FAILED, grants[i].rid}; grants[i].used = 0;
                if (enqueue_work(w, 1) < 0) abort();
            }
            pthread_mutex_unlock(&grant_mu);
            close(fd); fd = -1; seen = 0;
        } else poll(NULL, 0, 100);
next:   ;
    }
    if (fd >= 0) close(fd);
    return NULL;
}
static int plan_lock(const qe_plan *q, uint64_t *rid, unsigned *mode, unsigned *table) {
    int t = qe_table_id(q->table);
    if (t < 0) return -1;
    *table = (unsigned)t;
    uint32_t key = UINT32_MAX;
    if (q->op == QE_INSERT) {
        if (q->values[0].is_text || q->values[0].number < 1 ||
            q->values[0].number > QE_PAGES_PER_TABLE * QE_ROWS_PER_PAGE) return -1;
        key = (uint32_t)q->values[0].number;
    } else if (q->has_where && !strcmp(q->where_column, "id") && !q->where_value.is_text) {
        if (q->where_value.number < 1 || q->where_value.number > QE_PAGES_PER_TABLE * QE_ROWS_PER_PAGE) return -1;
        key = (uint32_t)q->where_value.number;
    }
    /* VIVA: scans use a table lock, while point operations use a row lock. */
    *rid = ((uint64_t)(t + 1) << 32) | key;
    *mode = q->op == QE_SELECT ? 1u : 2u;
    return 0;
}
static int save_before(transaction *t, const qe_plan *q, unsigned table) {
    if (q->op == QE_SELECT) return 0;
    unsigned first = 1, last = QE_PAGES_PER_TABLE * QE_ROWS_PER_PAGE;
    if (q->op == QE_INSERT) first = last = (unsigned)q->values[0].number;
    else if (q->has_where && !strcmp(q->where_column, "id") && !q->where_value.is_text)
        first = last = (unsigned)q->where_value.number;
    for (unsigned id = first; id <= last; ++id) {
        undo *u = malloc(sizeof(*u));
        if (!u) return -1;
        u->table = table; u->id = id;
        if (qe_read_row(&db, table, id, &u->before) < 0) { free(u); return -1; }
        u->next = t->changes; t->changes = u;
    }
    return 0;
}
static void start_query(struct dblm_message op) {
    qe_plan q; char error[128]; uint64_t rid; unsigned mode, table;
    if (qe_parse(op.text, &q, error, sizeof(error)) < 0 || plan_lock(&q, &rid, &mode, &table) < 0) {
        op.type = DBLM_RESULT; op.status = DBLM_FAILED; send_result(&op); return;
    }
    pthread_mutex_lock(&db_mu);
    transaction *t = find_txn(op.txn_id, op.generation);
    if (!t || !t->active) {
        pthread_mutex_unlock(&db_mu); op.type = DBLM_RESULT; op.status = DBLM_FAILED; send_result(&op); return;
    }
    pthread_mutex_lock(&grant_mu);
    int slot = -1;
    for (unsigned i = 0; i < GRANTS; ++i) if (!grants[i].used) { slot = (int)i; break; }
    if (slot < 0) {
        pthread_mutex_unlock(&grant_mu); pthread_mutex_unlock(&db_mu);
        op.type = DBLM_RESULT; op.status = DBLM_FAILED; send_result(&op); return;
    }
    ++t->inflight; grants[slot] = (grant_slot){1, op, rid};
    pthread_mutex_unlock(&db_mu);
    struct dblm_message lock = op;
    lock.type = DBLM_LOCK; lock.action = DBLM_ACQUIRE; lock.rid = rid; lock.mode = mode;
    int rc = send_lock(lock);
    if (rc < 0) grants[slot].used = 0;
    pthread_mutex_unlock(&grant_mu);
    if (rc < 0) {
        work w = {op, 1, DBLM_FAILED, rid}; if (enqueue_work(w, 1) < 0) abort();
    }
}
static void continue_query(work w) {
    qe_plan q; qe_result rows = {0}; char error[128]; unsigned table = 0, mode = 0; uint64_t rid = 0;
    int ok = w.status == DBLM_OK && qe_parse(w.op.text, &q, error, sizeof(error)) == 0 &&
        plan_lock(&q, &rid, &mode, &table) == 0;
    pthread_mutex_lock(&db_mu);
    transaction *t = find_txn(w.op.txn_id, w.op.generation);
    event_txn = w.op.txn_id;
    if (!t || !t->active) ok = 0;
    if (ok) {
        unsigned i = 0;
        while (i < t->nh && t->held[i] != rid) ++i;
        if (i == t->nh) {
            if (t->nh == HELD) ok = 0;
            else t->held[t->nh++] = rid;
        }
        // VIVA: before-images are captured while the X lock is held.
        if (ok && (save_before(t, &q, table) < 0 || qe_execute(&db, &q, &rows, error, sizeof(error)) < 0)) ok = 0;
    }
    if (t && t->inflight) --t->inflight;
    pthread_cond_broadcast(&txn_changed); pthread_mutex_unlock(&db_mu);
    w.op.type = DBLM_RESULT; w.op.status = DBLM_FAILED; w.op.rows = 0; w.op.text[0] = 0;
    unsigned affected = rows.count;
    if (ok && q.op != QE_SELECT) rows.count = 0;
    if (ok && run_executor(&rows, w.op.text, sizeof(w.op.text)) == 0) {
        w.op.status = DBLM_OK; w.op.rows = affected;
    }
    if (!ok) finish_txn(w.op.txn_id, w.op.generation, 0);
    send_result(&w.op);
}
static void *worker(void *unused) {
    (void)unused;
    for (;;) {
        while (sem_wait(&queued) < 0 && errno == EINTR) {}
        pthread_mutex_lock(&q_mu);
        if (!qcount) { pthread_mutex_unlock(&q_mu); if (atomic_load(&stopping)) break; continue; }
        work w = queue[qhead]; qhead = (qhead + 1) % QUEUE_SIZE; --qcount;
        pthread_mutex_unlock(&q_mu);
        while (sem_wait(&permits) < 0 && errno == EINTR) {}
        if (w.stage) continue_query(w); else start_query(w.op);
        sem_post(&permits);
    }
    return NULL;
}
static void *statistics(void *unused) {
    (void)unused;
    while (!atomic_load(&stopping)) {
        poll(NULL, 0, 1000);
        pthread_mutex_lock(&db_mu);
        dblm_event("M3","COUNTS",0,db.pool.hits,db.pool.misses);
        printf("STATS hits=%llu misses=%llu policy=%s\n", (unsigned long long)db.pool.hits,
            (unsigned long long)db.pool.misses, db.pool.policy == QE_FIFO ? "FIFO" : "LRU");
        fflush(stdout); pthread_mutex_unlock(&db_mu);
    }
    return NULL;
}
static void handle_message(struct dblm_message m) {
    m.text[sizeof(m.text)-1] = 0;
    int rc;
    if (!strcasecmp(m.text, "BEGIN")) rc = begin_txn(m);
    else if (!strcasecmp(m.text, "COMMIT")) rc = finish_txn(m.txn_id, m.generation, 1);
    else if (!strcasecmp(m.text, "ROLLBACK")) rc = finish_txn(m.txn_id, m.generation, 0);
    else {
        if (enqueue_work((work){m, 0, 0, 0}, 0) == 0) return;
        rc = -1;
    }
    m.type = DBLM_RESULT; m.status = rc == 1 ? DBLM_COMMITTED : rc ? DBLM_FAILED : DBLM_OK; m.rows = 0;
    send_result(&m);
}
static void control_input(void) {
    static char line[64]; static unsigned n;
    struct pollfd p = {STDIN_FILENO, POLLIN, 0};
    if (poll(&p, 1, 0) <= 0) return;
    char buf[128]; ssize_t count = read(STDIN_FILENO, buf, sizeof(buf));
    if (count <= 0) return;
    for (ssize_t i = 0; i < count; ++i) {
        if (buf[i] != '\n') { if (n + 1 < sizeof(line)) line[n++] = buf[i]; continue; }
        line[n] = 0;
        pthread_mutex_lock(&db_mu);
        if (!strcmp(line, "MODE fifo")) { db.pool.policy = QE_FIFO; dblm_event("M3", "POOL", 0, db.pool.size, QE_FIFO); }
        else if (!strcmp(line, "MODE lru")) { db.pool.policy = QE_LRU; dblm_event("M3", "POOL", 0, db.pool.size, QE_LRU); }
        else {
            unsigned size;
            if (sscanf(line, "SIZE %u", &size) == 1 && size >= 1 && size <= QE_MAX_FRAMES) {
                qe_policy policy = db.pool.policy;
                qe_flush(&db.pool);
                qe_pool_init(&db.pool, db.disk, size, policy);
                db.pool.event = pool_event; db.pool.frame_event = frame_event;
                dblm_event("M3", "POOL_RESET", 0, size, policy);
            }
        }
        pthread_mutex_unlock(&db_mu); n = 0;
    }
}
int main(void) {
    if (qe_database_init(&db, 4, QE_LRU) || sem_init(&queued, 0, 0) || sem_init(&permits, 0, WORKERS)) return 1;
    db.pool.event = pool_event; db.pool.frame_event = frame_event;
    if (pipe2(child_pipe, O_CLOEXEC) < 0) return 1;
    int flags = fcntl(child_pipe[1], F_GETFL);
    if (flags < 0 || fcntl(child_pipe[1], F_SETFL, flags | O_NONBLOCK) < 0) return 1;
    struct sigaction sa = {0}; sa.sa_handler = stop_handler; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) || sigaction(SIGTERM, &sa, NULL)) return 1;
    sa.sa_handler = child_handler; sa.sa_flags = SA_NOCLDSTOP | SA_RESTART;
    if (sigaction(SIGCHLD, &sa, NULL)) return 1;
    sa.sa_handler = SIG_IGN; sa.sa_flags = 0; if (sigaction(SIGPIPE, &sa, NULL)) return 1;
    ssize_t len = readlink("/proc/self/exe", exec_path, sizeof(exec_path)-1);
    if (len < 0) return 1;
    exec_path[len] = 0; char *slash = strrchr(exec_path, '/');
    if (!slash || (size_t)(slash-exec_path) + sizeof("/query_exec") > sizeof(exec_path)) return 1;
    strcpy(slash, "/query_exec");
    if (dblm_create_fifo(FIFO_LOCK_REQ) < 0) return 1;
    if (dblm_create_fifo(FIFO_RESULT) < 0) { unlink(FIFO_LOCK_REQ); return 1; }
    pthread_t collector, grants_thread, stats, workers[WORKERS];
    if (pthread_create(&collector, NULL, collect_children, NULL) ||
        pthread_create(&grants_thread, NULL, demux, NULL) || pthread_create(&stats, NULL, statistics, NULL)) return 1;
    pthread_attr_t attr; pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_RR);
    struct sched_param param = {.sched_priority = sched_get_priority_min(SCHED_RR)};
    pthread_attr_setschedparam(&attr, &param);
    int fallback_logged = 0;
    for (unsigned i = 0; i < WORKERS; ++i) {
        int rc = pthread_create(&workers[i], &attr, worker, NULL);
        if (rc == EPERM) {
            // VIVA: unprivileged users normally cannot select SCHED_RR.
            if (!fallback_logged++) dblm_log("queryd", "SCHED_RR denied; using default scheduling");
            rc = pthread_create(&workers[i], NULL, worker, NULL);
        }
        if (rc) return 1;
    }
    pthread_attr_destroy(&attr);
    puts("queryd ready"); fflush(stdout);
    dblm_event("M3", "POOL", 0, db.pool.size, db.pool.policy);
    int fd = -1;
    while (!atomic_load(&stopping)) {
        control_input();
        if (fd >= 0 && !dblm_same_fifo(fd, FIFO_TXN_OPS)) { close(fd); fd = -1; }
        if (fd < 0) { fd = dblm_open_fifo(FIFO_TXN_OPS, O_RDWR); if (fd < 0) { poll(NULL, 0, 100); continue; } }
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0 || !(p.revents & POLLIN)) continue;
        struct dblm_message m;
        if (read_full(fd, &m, sizeof(m)) != sizeof(m) || m.magic != DBLM_MAGIC ||
            m.len != sizeof(m) || m.type != DBLM_OP) continue;
        handle_message(m);
    }
    if (fd >= 0) close(fd);
    pthread_mutex_lock(&grant_mu);
    for (unsigned i = 0; i < GRANTS; ++i) if (grants[i].used) {
        work w = {grants[i].op, 1, DBLM_FAILED, grants[i].rid}; grants[i].used = 0;
        if (enqueue_work(w, 1) < 0) abort();
    }
    pthread_mutex_unlock(&grant_mu);
    for (unsigned i = 0; i < WORKERS; ++i) sem_post(&queued);
    for (unsigned i = 0; i < WORKERS; ++i) pthread_join(workers[i], NULL);
    pthread_join(grants_thread, NULL); pthread_join(stats, NULL);
    sa.sa_handler = SIG_IGN; sa.sa_flags = 0; sigaction(SIGCHLD, &sa, NULL);
    close(child_pipe[1]); pthread_join(collector, NULL); close(child_pipe[0]);
    if (reqfd >= 0) close(reqfd);
    if (resultfd >= 0) close(resultfd);
    unlink(FIFO_LOCK_REQ); unlink(FIFO_RESULT);
    sem_destroy(&queued); sem_destroy(&permits);
    return 0;
}
