/* Owner: Hussain Mehdi. Lock daemon.
 * OS concepts: FIFOs, pipes, processes, signals, pthreads and semaphores. */
#include "dblm_proto.h"
#include "lock_table.h"
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>

typedef struct node { struct dblm_message msg; struct node *next; } node;
typedef struct { unsigned id; uint64_t rid, generation; lm_mode mode; } pending;
typedef struct { struct dblm_message msg; int abort_channel; } outgoing;
static lm_table table;
static pthread_mutex_t table_mu = PTHREAD_MUTEX_INITIALIZER, queue_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t process_mu = PTHREAD_MUTEX_INITIALIZER;
static sem_t requests, ticks, detector_done;
static _Atomic int stopping;
static node *head, *tail;
static pending waiting[LM_RESOURCES * LM_TXNS];
static unsigned nw;
static outgoing out[LM_RESOURCES * LM_TXNS + 4];
static unsigned no;
static int audit_fd = -1, grant_fd = -1, abort_fd = -1;
static void process(struct dblm_message m);

static void signal_handler(int sig) {
    if (sig == SIGALRM) { sem_post(&ticks); alarm(1); }
    else { atomic_store(&stopping, 1); sem_post(&requests); sem_post(&ticks); }
}
static void enqueue(struct dblm_message msg) {
    node *n = malloc(sizeof(*n));
    if (!n) { dblm_log("lockd", "request allocation failed"); return; }
    n->msg = msg; n->next = NULL;
    pthread_mutex_lock(&queue_mu);
    if (tail) tail->next = n; else head = n;
    tail = n;
    pthread_mutex_unlock(&queue_mu);
    sem_post(&requests); // VIVA: one post represents one queued request.
}
static int dequeue(struct dblm_message *msg) {
    pthread_mutex_lock(&queue_mu);
    node *n = head;
    if (n) { head = n->next; if (!head) tail = NULL; }
    pthread_mutex_unlock(&queue_mu);
    if (!n) return 0;
    *msg = n->msg; free(n); return 1;
}
static void *listen_requests(void *unused) {
    (void)unused;
    int fd = -1;
    while (!atomic_load(&stopping) && fd < 0) {
        // VIVA: O_RDWR prevents a startup wait for a writer on Linux.
        fd = dblm_open_fifo(FIFO_LOCK_REQ, O_RDWR);
        if (fd < 0) { struct pollfd p = {-1, 0, 0}; poll(&p, 0, 100); }
    }
    while (!atomic_load(&stopping)) {
        // VIVA: reopen when the owning daemon replaces a stale FIFO inode.
        if (fd >= 0 && !dblm_same_fifo(fd, FIFO_LOCK_REQ)) { close(fd); fd = -1; }
        if (fd < 0) {
            fd = dblm_open_fifo(FIFO_LOCK_REQ, O_RDWR);
            if (fd < 0) { poll(NULL, 0, 100); continue; }
        }
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0) continue;
        struct dblm_message m;
        if (read_full(fd, &m, sizeof(m)) == sizeof(m) && m.magic == DBLM_MAGIC &&
            m.len == sizeof(m) && m.type == DBLM_LOCK) enqueue(m);
    }
    if (fd >= 0) close(fd);
    return NULL;
}
static void *detector(void *unused) {
    (void)unused;
    while (!atomic_load(&stopping)) {
        while (sem_wait(&ticks) < 0 && errno == EINTR) {}
        if (atomic_load(&stopping)) break;
        struct dblm_message m = {0}; m.type = DBLM_CONTROL; m.status = 0;
        process(m); // VIVA: serialize checks and replies with incoming requests.
    }
    sem_post(&detector_done);
    return NULL;
}
static void reply(unsigned id, uint64_t generation, int status, int abort_channel) {
    if (no >= sizeof(out)/sizeof(out[0])) return;
    struct dblm_message m = {0};
    m.magic = DBLM_MAGIC; m.len = sizeof(m); m.type = abort_channel ? DBLM_ABORT : DBLM_REPLY;
    m.txn_id = id; m.generation = generation; m.status = status;
    out[no++] = (outgoing){m, abort_channel};
}
static void forget(unsigned id) {
    for (unsigned i = 0; i < nw;) {
        if (waiting[i].id != id) { ++i; continue; }
        waiting[i] = waiting[--nw];
    }
}
static void wake_replies(void) {
    for (unsigned i = 0; i < nw;) {
        pending w = waiting[i];
        if (!lm_holds(&table, w.id, w.rid, w.mode)) { ++i; continue; }
        reply(w.id, w.generation, DBLM_OK, 0);
        dblm_event("M1", "GRANT", w.id, w.rid, w.mode);
        waiting[i] = waiting[--nw];
    }
}
static int resource_overlaps(uint64_t a, uint64_t b) {
    return (a >> 32) == (b >> 32) &&
        (a == b || (uint32_t)a == LM_TABLE_KEY || (uint32_t)b == LM_TABLE_KEY);
}
static void emit_snapshot(void) {
    if (!getenv("DBLM_EVENT_FD")) return;
    dblm_event("M1", "SNAP_BEGIN", 0, 0, 0);
    for (unsigned i = 0; i < LM_RESOURCES; ++i) {
        const lm_resource *r = &table.resources[i];
        if (!r->used) continue;
        for (unsigned h = 0; h < r->nh; ++h)
            dblm_event("M1", "HELD", r->holders[h].txn, r->rid, r->holders[h].mode);
        for (unsigned w = 0; w < r->nw; ++w) {
            lm_waiter x = r->waiters[w];
            dblm_event("M1", "QUEUED", x.txn, r->rid, x.mode);
            for (unsigned j = 0; j < LM_RESOURCES; ++j) {
                const lm_resource *other = &table.resources[j];
                if (!other->used || !resource_overlaps(r->rid, other->rid)) continue;
                for (unsigned h = 0; h < other->nh; ++h) {
                    lm_holder y = other->holders[h];
                    if (x.txn != y.txn && !lm_compatible(x.mode, y.mode))
                        dblm_event("M1", "EDGE", x.txn, y.txn, r->rid);
                }
                for (unsigned v = 0; v < other->nw; ++v) {
                    lm_waiter y = other->waiters[v];
                    if (y.seq < x.seq && !lm_compatible(x.mode, y.mode))
                        dblm_event("M1", "EDGE", x.txn, y.txn, r->rid);
                }
            }
        }
    }
    dblm_event("M1", "SNAP_END", 0, 0, 0);
}
static void process(struct dblm_message m) {
    pthread_mutex_lock(&process_mu);
    no = 0;
    pthread_mutex_lock(&table_mu);
    if (m.type == DBLM_CONTROL) {
        if (m.status == DBLM_DETECT) { table.policy = LM_DETECT; puts("MODE detect"); fflush(stdout); }
        else if (m.status == DBLM_WAIT_DIE) { table.policy = LM_WAIT_DIE; puts("MODE waitdie"); fflush(stdout); }
        else if (m.status == 3) { /* DUMP */ }
        else if (table.policy == LM_DETECT) {
            unsigned victim = lm_cycle_victim(&table);
            if (victim) {
                uint64_t blocked_rid = 0;
                for (unsigned i = 0; i < nw; ++i)
                    if (waiting[i].id == victim) { blocked_rid = waiting[i].rid; break; }
                // VIVA: report the resource the victim is waiting for.
                dblm_event("M1", "DEADLOCK", victim, blocked_rid, 0);
                emit_snapshot();
                uint64_t gen = 0;
                for (unsigned i = 0; i < nw; ++i) if (waiting[i].id == victim) gen = waiting[i].generation;
                lm_cancel_wait(&table, victim); forget(victim);
                reply(victim, gen, DBLM_VICTIM, 0); reply(victim, gen, DBLM_VICTIM, 1);
                dblm_event("M1", "ABORT", victim, gen, 0);
                wake_replies();
                wake_replies();
            }
        }
    } else if (m.action == DBLM_CLEANUP || m.action == DBLM_UNLOCK) {
        if (m.action == DBLM_CLEANUP) {
            unsigned released = 0;
            // VIVA: record each held resource before removing the transaction.
            for (unsigned i = 0; i < LM_RESOURCES; ++i)
                for (unsigned h = 0; h < table.resources[i].nh; ++h)
                    if (table.resources[i].holders[h].txn == m.txn_id) {
                        dblm_event("M1", "RELEASE", m.txn_id, table.resources[i].rid, m.action);
                        ++released;
                    }
            lm_release_all(&table, (unsigned)m.txn_id); forget((unsigned)m.txn_id);
            dblm_event("M1", "CLEANUP", m.txn_id, released, m.generation);
        } else {
            lm_release(&table, (unsigned)m.txn_id, m.rid);
            dblm_event("M1", "RELEASE", m.txn_id, m.rid, m.action);
        }
        wake_replies();
    } else if (m.action == DBLM_ACQUIRE && m.txn_id <= UINT32_MAX) {
        unsigned id = (unsigned)m.txn_id;
        int reentrant = lm_holds(&table, id, m.rid, (lm_mode)m.mode);
        lm_result r = lm_request(&table, id, m.timestamp, m.rid, (lm_mode)m.mode);
        if (r == LM_GRANTED) { reply(id, m.generation, DBLM_OK, 0);
            dblm_event("M1", reentrant ? "REENTER" : "GRANT", id, m.rid, m.mode); }
        else if (r == LM_WAITING) {
            int exists = 0;
            for (unsigned i = 0; i < nw; ++i) if (waiting[i].id == id) exists = 1;
            if (!exists && nw < sizeof(waiting)/sizeof(waiting[0]))
                waiting[nw++] = (pending){id, m.rid, m.generation, (lm_mode)m.mode};
            reply(id, m.generation, DBLM_WAIT, 0);
            dblm_event("M1", "WAIT", id, m.rid, m.mode);
        } else { reply(id, m.generation, r == LM_ABORT ? DBLM_VICTIM : DBLM_FAILED, 0);
            if (r == LM_ABORT) { lm_cancel_wait(&table, id); forget(id);
                dblm_event("M1", "ABORT", id, m.generation, 0);
                reply(id, m.generation, DBLM_VICTIM, 1); wake_replies(); }
        }
    }
    // VIVA: a snapshot is taken while the table and wait edges are consistent.
    if (m.type == DBLM_CONTROL && m.status == 3) emit_snapshot();
    pthread_mutex_unlock(&table_mu);
    // VIVA: FIFO and audit writes occur after releasing the lock-table mutex.
    if (audit_fd >= 0 && m.type == DBLM_LOCK) {
        char line[160];
        int n = snprintf(line, sizeof(line), "txn=%llu rid=%llu action=%u mode=%u\n",
                         (unsigned long long)m.txn_id, (unsigned long long)m.rid,
                         m.action, m.mode);
        if (n > 0 && (size_t)n < sizeof(line) && write_full(audit_fd, line, (size_t)n) < 0)
            dblm_log("lockd", "audit pipe closed");
    }
    for (unsigned i = 0; i < no; ++i) {
        int *fd = out[i].abort_channel ? &abort_fd : &grant_fd;
        if (*fd < 0) *fd = dblm_open_fifo(out[i].abort_channel ? FIFO_LOCK_ABORT : FIFO_LOCK_GRANT, O_WRONLY);
        if (*fd < 0 || write_full(*fd, &out[i].msg, sizeof(m)) != sizeof(m)) {
            dblm_log("lockd", "reply peer unavailable");
            if (*fd >= 0) close(*fd);
            *fd = -1;
        }
        char line[128];
        int n = snprintf(line, sizeof(line), "txn=%llu status=%d channel=%d\n",
            (unsigned long long)out[i].msg.txn_id, out[i].msg.status, out[i].abort_channel);
        if (n > 0 && (size_t)n < sizeof(line) && audit_fd >= 0)
            if (write_full(audit_fd, line, (size_t)n) < 0) dblm_log("lockd", "audit pipe closed");
    }
    pthread_mutex_unlock(&process_mu);
}
static void control_input(int *enabled) {
    static char line[80]; static unsigned used;
    struct pollfd p = {STDIN_FILENO, POLLIN, 0};
    if (!*enabled || poll(&p, 1, 0) <= 0) return;
    char buf[128]; ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
    if (n <= 0) { *enabled = 0; return; }
    for (ssize_t i = 0; i < n; ++i) {
        if (buf[i] != '\n') { if (used + 1 < sizeof(line)) line[used++] = buf[i]; continue; }
        line[used] = 0;
        struct dblm_message m = {0}; m.type = DBLM_CONTROL;
        if (!strcmp(line, "MODE detect")) m.status = DBLM_DETECT;
        else if (!strcmp(line, "MODE waitdie")) m.status = DBLM_WAIT_DIE;
        else if (!strcmp(line, "DUMP")) m.status = 3;
        else if (!strcmp(line, "STOP")) { atomic_store(&stopping, 1); sem_post(&ticks); }
        if (m.status) enqueue(m);
        used = 0;
    }
}
int main(void) {
    int pipefd[2], created_grant = 0, created_abort = 0;
    if (sem_init(&requests, 0, 0) || sem_init(&ticks, 0, 0) || sem_init(&detector_done, 0, 0)) return 1;
    struct sigaction sa = {0}; sa.sa_handler = signal_handler; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) || sigaction(SIGTERM, &sa, NULL) || sigaction(SIGALRM, &sa, NULL)) return 1;
    struct sigaction ign = {0}; ign.sa_handler = SIG_IGN; sigemptyset(&ign.sa_mask);
    if (sigaction(SIGPIPE, &ign, NULL)) return 1;
    if (dblm_create_fifo(FIFO_LOCK_GRANT) < 0) return 1;
    created_grant = 1;
    if (dblm_create_fifo(FIFO_LOCK_ABORT) < 0) goto fail;
    created_abort = 1;
    char path[1024]; ssize_t len = readlink("/proc/self/exe", path, sizeof(path)-1);
    if (len < 0 || pipe(pipefd) < 0) goto fail;
    path[len] = 0; char *slash = strrchr(path, '/');
    if (!slash || (size_t)(slash-path) + sizeof("/lm_audit") > sizeof(path)) goto fail;
    strcpy(slash, "/lm_audit");
    pid_t child = fork();
    if (child == 0) { close(pipefd[1]); if (dup2(pipefd[0], STDIN_FILENO) < 0) _exit(126);
        close(pipefd[0]); execl(path, "lm_audit", (char *)NULL); _exit(127); }
    if (child < 0) { close(pipefd[0]); close(pipefd[1]); goto fail; }
    close(pipefd[0]); audit_fd = pipefd[1];
    lm_init(&table, LM_DETECT);
    pthread_t listener, detector_thread; pthread_attr_t attr;
    if (pthread_attr_init(&attr) || pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED)) return 1;
    if (pthread_create(&listener, NULL, listen_requests, NULL) ||
        pthread_create(&detector_thread, &attr, detector, NULL)) return 1;
    pthread_attr_destroy(&attr);
    puts("lockd ready"); fflush(stdout); alarm(1);
    int input = 1;
    while (!atomic_load(&stopping)) {
        if (child > 0) {
            pthread_mutex_lock(&process_mu);
            if (waitpid(child, NULL, WNOHANG) == child) {
                // VIVA: reap an unexpectedly exited audit child before it becomes a zombie.
                close(audit_fd); audit_fd = -1; child = -1;
                dblm_log("lockd", "audit child exited; continuing without audit");
            }
            pthread_mutex_unlock(&process_mu);
        }
        control_input(&input);
        struct timespec deadline; clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_nsec += 100000000;
        if (deadline.tv_nsec >= 1000000000) { ++deadline.tv_sec; deadline.tv_nsec -= 1000000000; }
        if (sem_timedwait(&requests, &deadline) < 0) continue;
        struct dblm_message m;
        if (dequeue(&m)) process(m);
    }
    alarm(0); atomic_store(&stopping, 1); sem_post(&ticks);
    pthread_join(listener, NULL);
    while (sem_wait(&detector_done) < 0 && errno == EINTR) {}
    struct dblm_message discarded; while (dequeue(&discarded)) {}
    if (grant_fd >= 0) close(grant_fd);
    if (abort_fd >= 0) close(abort_fd);
    if (audit_fd >= 0) close(audit_fd);
    if (child > 0) {
        kill(child, SIGTERM);
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    }
    unlink(FIFO_LOCK_GRANT); unlink(FIFO_LOCK_ABORT);
    sem_destroy(&requests); sem_destroy(&ticks); sem_destroy(&detector_done);
    return 0;
fail:
    if (created_grant) unlink(FIFO_LOCK_GRANT);
    if (created_abort) unlink(FIFO_LOCK_ABORT);
    return 1;
}
