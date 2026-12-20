/* Owner: Muhammad Ehtisham. Scheduler daemon.
 * OS concepts: pthreads, process supervision, semaphores, signals and FIFO IPC. */
#define _GNU_SOURCE
#include "dblm_proto.h"
#include "scheduler.h"
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <time.h>

typedef struct {
    unsigned id, ops, hold_ms;
    uint64_t age, generation, retry_at;
    char script[2048];
    pthread_t thread;
    pid_t pid;
    unsigned result_action;
    int paused, finished, ok, retired, result_ready, result_ok, aborted, retry_pending, cleanup_ok;
    int yielded_block, unblock_pending, cleaning, user_killed, result_committed, committing;
} runner;
static sc_scheduler sched;
static runner runners[SC_MAX_JOBS];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static sem_t slots;
static _Atomic int stopping;
static unsigned tick_ms = 100, quantum = 3, nr;
static unsigned commit_ms = 100;
static unsigned next_hold_ms;
static _Atomic unsigned timeout_ms;
static _Atomic int protect_commit;
static char worker_path[1024];
static int ops_created;
static void on_stop(int sig) { (void)sig; atomic_store(&stopping, 1); }
static uint64_t millis(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
static runner *find_runner(unsigned id) {
    for (unsigned i = 0; i < nr; ++i) if (runners[i].id == id) return &runners[i];
    return NULL;
}
static int is_running(unsigned id) {
    return sched.running >= 0 && sched.jobs[sched.running].id == id;
}
static int send_rollback(runner *r) {
    struct dblm_message m = {0};
    m.magic = DBLM_MAGIC; m.len = sizeof(m); m.type = DBLM_OP; m.txn_id = r->id;
    m.timestamp = r->age; m.generation = r->generation; m.action = UINT_MAX;
    strcpy(m.text, "ROLLBACK");
    int fd = -1;
    for (unsigned tries = 0; tries < 100 && !atomic_load(&stopping); ++tries) {
        fd = dblm_open_fifo(FIFO_TXN_OPS, O_WRONLY);
        if (fd >= 0) break;
        poll(NULL, 0, 20);
    }
    if (fd < 0) return -1;
    ssize_t n = write_full(fd, &m, sizeof(m)); close(fd);
    if (n != sizeof(m)) return -1;
    pthread_mutex_lock(&mu);
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 8;
    while (!(r->result_ready && r->result_action == UINT_MAX) && !atomic_load(&stopping))
        if (pthread_cond_timedwait(&changed, &mu, &until) == ETIMEDOUT) break;
    int ok = r->result_ready && r->result_action == UINT_MAX
        ? (r->result_committed ? 2 : r->result_ok ? 1 : 0) : 0;
    r->result_ready = 0;
    pthread_mutex_unlock(&mu);
    return ok == 2 ? 1 : ok ? 0 : -1;
}
static pid_t spawn_worker(runner *r, int *input, int *output) {
    int in[2], out[2];
    if (pipe(in) < 0) return -1;
    if (pipe(out) < 0) { close(in[0]); close(in[1]); return -1; }
    for (int i = 0; i < 2; ++i) { fcntl(in[i], F_SETFD, FD_CLOEXEC); fcntl(out[i], F_SETFD, FD_CLOEXEC); }
    char id[32], age[32], generation[32], tick[32], protect[8], delay[16], hold[16];
    snprintf(id, sizeof(id), "%u", r->id); snprintf(age, sizeof(age), "%llu", (unsigned long long)r->age);
    snprintf(generation, sizeof(generation), "%llu", (unsigned long long)r->generation);
    snprintf(tick, sizeof(tick), "%u", tick_ms);
    snprintf(protect,sizeof(protect),"%d",protect_commit);
    snprintf(delay,sizeof(delay),"%u",commit_ms);
    snprintf(hold,sizeof(hold),"%u",r->hold_ms);
    sigset_t block, previous;
    sigemptyset(&block); sigaddset(&block, SIGUSR1); sigaddset(&block,SIGUSR2); sigaddset(&block,SIGURG);
    pthread_sigmask(SIG_BLOCK, &block, &previous);
    pid_t pid = fork();
    if (pid == 0) {
        // VIVA: establish the process group in both parent and child to close the race.
        setpgid(0, 0);
        if (dup2(in[0], STDIN_FILENO) < 0 || dup2(out[1], STDOUT_FILENO) < 0) _exit(126);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        execl(worker_path, "txn_worker", id, age, generation, tick, r->script,
              protect, delay, hold, (char *)NULL); _exit(127);
    }
    pthread_sigmask(SIG_SETMASK, &previous, NULL);
    close(in[0]); close(out[1]);
    if (pid < 0) { close(in[1]); close(out[0]); return -1; }
    if (setpgid(pid, pid) < 0 && errno != EACCES && errno != ESRCH) perror("setpgid");
    *input = in[1]; *output = out[0]; return pid;
}
static void *run_job(void *arg) {
    runner *r = arg;
    pthread_mutex_lock(&mu);
    for (;;) {
        while (!atomic_load(&stopping) && !r->retired && !is_running(r->id))
            pthread_cond_wait(&changed, &mu);
        if (atomic_load(&stopping) || r->retired) break;
        pthread_mutex_unlock(&mu);
        int input = -1, output = -1;
        pid_t pid = spawn_worker(r, &input, &output);
        pthread_mutex_lock(&mu);
        r->pid = pid; pthread_cond_broadcast(&changed);
        if (pid>0 && r->user_killed) killpg(pid,SIGTERM);
        if (pid > 0) { printf("START %u %ld\n", r->id, (long)pid); fflush(stdout); }
        pthread_mutex_unlock(&mu);
        int status = 0, committed = 0;
        char partial[64]; size_t used=0;
        while (pid > 0 && !atomic_load(&stopping)) {
            pid_t w = waitpid(pid, &status, WNOHANG | WUNTRACED);
            if (w == pid) {
                if (WIFSTOPPED(status)) {
                    pthread_mutex_lock(&mu); r->paused = 1; pthread_cond_broadcast(&changed);
                    while (r->paused && !atomic_load(&stopping)) pthread_cond_wait(&changed, &mu);
                    pthread_mutex_unlock(&mu); continue;
                }
                break;
            }
            if (w < 0 && errno != EINTR) { status = 1; break; }
            struct pollfd p = {output, POLLIN, 0};
            if (poll(&p, 1, 25) <= 0 || !(p.revents & POLLIN)) continue;
            char line[128]; unsigned index;
            ssize_t n = read(output, line, sizeof(line)-1);
            if (n <= 0) continue;
            for (ssize_t k=0; k<n; ++k) {
            if (line[k]!='\n') { if (used+1<sizeof(partial)) partial[used++]=line[k]; continue; }
            partial[used]=0; used=0;
            if (sscanf(partial, "OP %u", &index) == 1) {
                pthread_mutex_lock(&mu);
                while (!(r->result_ready && r->result_action == index && is_running(r->id)) &&
                       !r->aborted && (!r->user_killed || r->committing) && !atomic_load(&stopping))
                    pthread_cond_wait(&changed, &mu);
                char ack = r->result_ready && r->result_action == index && r->result_ok && !r->aborted ? 'Y' : 'N';
                r->result_ready = 0;
                pthread_mutex_unlock(&mu);
                if (write(input, &ack, 1) != 1) break;
                printf("PROGRESS %u %u\n", r->id, index); fflush(stdout);
                dblm_event("M2", "PROGRESS", r->id, index, r->generation);
            } else if (!strcmp(partial,"COMMIT")) committed = 1;
            else if (!strcmp(partial,"COMMITTING")) {
                pthread_mutex_lock(&mu); r->committing=1; pthread_mutex_unlock(&mu);
                dblm_event("M2","COMMITTING",r->id,r->generation,0);
            }
            else {
                long helper;
                if (sscanf(partial,"HELPER %ld",&helper)==1)
                    dblm_event("M2","HELPER",r->id,(uint64_t)helper,0);
            }
            }
        }
        if (pid > 0 && atomic_load(&stopping)) {
            killpg(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        } else if (pid > 0 && !committed) {
            /* COMMIT can arrive immediately before exit; drain the last pipe bytes. */
            char line[64]; ssize_t n = read(output, line, sizeof(line)-1);
            if (n > 0) { line[n] = 0; committed = strstr(line, "COMMIT\n") != NULL; }
        }
        if (pid>0) {
            // VIVA: adopted descendants stay in the worker's process group.
            killpg(pid,SIGKILL);
            while (waitpid(-pid,NULL,0)>0 || errno==EINTR) { errno=0; }
        }
        if (input >= 0) close(input);
        if (output >= 0) close(output);
        pthread_mutex_lock(&mu);
        r->pid=-1;
        int success = pid > 0 && committed && !r->aborted;
        r->result_ready = 0; r->cleaning = !success;
        if (!success && r->user_killed && !r->committing) {
            const sc_job *job=sc_get(&sched,r->id);
            if (job && (job->state==SC_RUNNING || job->state==SC_READY || job->state==SC_BLOCKED)) {
                int was_ready=job->state==SC_READY, was_running=job->state==SC_RUNNING;
                if (sc_abort(&sched,r->id)==0) {
                    if (was_ready) sem_post(&slots);
                    // VIVA: free the CPU slot while timeout recovery waits.
                    if (was_running) r->yielded_block=1;
                    pthread_cond_broadcast(&changed);
                }
            }
        }
        pthread_mutex_unlock(&mu);
        int recovery=0;
        if (!success && !atomic_load(&stopping)) {
            unsigned timeout=atomic_load(&timeout_ms);
            if (timeout) {
                // VIVA: the comparison mode retains locks until their timeout expires.
                struct timespec delay={timeout/1000,(long)(timeout%1000)*1000000};
                while (nanosleep(&delay,&delay)<0 && errno==EINTR) {}
            }
            recovery=send_rollback(r);
            if (recovery==1) success=1;
        }
        int cleaned = success || atomic_load(&stopping) || recovery == 0;
        pthread_mutex_lock(&mu);
        r->pid = -1; r->finished = 1;
        r->ok = success; r->cleanup_ok = cleaned;
        pthread_cond_broadcast(&changed);
        while (r->finished && !r->retired && !atomic_load(&stopping)) pthread_cond_wait(&changed, &mu);
    }
    pthread_mutex_unlock(&mu); return NULL;
}
static void *fifo_reader(void *unused) {
    (void)unused;
    int result = -1, abortfd = -1;
    while (!atomic_load(&stopping)) {
        if (result >= 0 && !dblm_same_fifo(result, FIFO_RESULT)) { close(result); result = -1; }
        if (abortfd >= 0 && !dblm_same_fifo(abortfd, FIFO_LOCK_ABORT)) { close(abortfd); abortfd = -1; }
        if (result < 0) result = dblm_open_fifo(FIFO_RESULT, O_RDWR);
        if (abortfd < 0) abortfd = dblm_open_fifo(FIFO_LOCK_ABORT, O_RDWR);
        struct pollfd fds[] = {{result, POLLIN, 0}, {abortfd, POLLIN, 0}};
        if (poll(fds, 2, 100) <= 0) continue;
        for (unsigned i = 0; i < 2; ++i) if (fds[i].revents & POLLIN) {
            struct dblm_message m;
            if (read_full(fds[i].fd, &m, sizeof(m)) != sizeof(m) || m.magic != DBLM_MAGIC || m.txn_id > UINT32_MAX) continue;
            pthread_mutex_lock(&mu);
            runner *r = find_runner((unsigned)m.txn_id);
            if (r && r->generation == m.generation && i == 0 && (!r->cleaning || m.action == UINT_MAX)) {
                if (m.status == DBLM_WAIT) {
                    if (is_running(r->id) && sc_block(&sched) == 0) {
                        r->yielded_block = 1;
                        dblm_event("M2", "BLOCKED", r->id, m.action, 0);
                    }
                } else {
                    r->result_ready = 1; r->result_ok = m.status == DBLM_OK;
                    r->result_committed = m.status == DBLM_COMMITTED; r->result_action = m.action;
                    if (m.status == DBLM_OK && m.text[0] && m.rows) {
                        for (size_t j = 0; j < sizeof(m.text) && m.text[j]; ++j)
                            if (m.text[j] == '\n') m.text[j] = '|';
                        printf("ROWS %u %u %s\n", r->id, m.action, m.text); fflush(stdout);
                    }
                    const sc_job *j = sc_get(&sched, r->id);
                    if (j && j->state == SC_BLOCKED) r->unblock_pending = 1;
                }
            }
            if (r && r->generation == m.generation && i == 1) {
                r->aborted = 1;
                if (r->pid > 0) { kill(-r->pid, SIGTERM); kill(r->pid, SIGCONT); }
            }
            pthread_cond_broadcast(&changed); pthread_mutex_unlock(&mu);
        }
    }
    if (result >= 0) close(result);
    if (abortfd >= 0) close(abortfd);
    return NULL;
}
static struct timespec deadline_after(unsigned ms) {
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { ++t.tv_sec; t.tv_nsec -= 1000000000; }
    return t;
}
static void complete_job(runner *r) {
    const sc_job *j = sc_get(&sched, r->id);
    if (r->ok && j) {
        if (is_running(r->id)) sc_finish(&sched);
        else {
            // VIVA: a commit decision can arrive after the worker has exited.
            sc_job *resolved=&sched.jobs[j-sched.jobs];
            resolved->state=SC_COMMITTED; sched.completed_wait+=resolved->wait_total;
        }
        r->retired = 1; printf("COMMIT %u\n", r->id);
        dblm_event("M2", "COMMIT", r->id, r->generation, (uint64_t)sc_average_wait(&sched));
    } else {
        if (j && j->state != SC_ABORTED) {
            int was_ready=j->state==SC_READY;
            if (sc_abort(&sched,r->id)==0 && was_ready) sem_post(&slots);
        }
        dblm_event("M2", "ABORT", r->id, r->generation, r->cleanup_ok);
        printf("ABORT %u\n", r->id);
        if (j && j->retries < 3 && r->cleanup_ok && !r->user_killed) {
            // VIVA: retain the original age while delaying the next attempt.
            r->retry_at = millis() + (100u << j->retries);
            r->retry_pending = 1;
        } else r->retired = 1;
    }
    r->finished = 0; r->yielded_block = 0; r->unblock_pending = 0;
    fflush(stdout); pthread_cond_broadcast(&changed);
}
static void *dispatch(void *unused) {
    (void)unused;
    pthread_mutex_lock(&mu);
    while (!atomic_load(&stopping)) {
        uint64_t now = millis();
        for (unsigned i = 0; i < nr; ++i) {
            runner *r = &runners[i];
            if (r->finished) { complete_job(r); continue; }
            if (r->unblock_pending && sem_trywait(&slots) == 0) {
                if (sc_unblock(&sched, r->id, now) == 0) r->unblock_pending = 0;
                else sem_post(&slots);
            }
            if (!r->retry_pending || r->retry_at > now) continue;
            if (sem_trywait(&slots) == 0) {
                if (sc_restart(&sched, r->id, now) == 0) {
                    r->retry_pending = 0; r->finished = 0; r->aborted = 0; r->cleaning = 0; r->committing=0;
                    r->generation = sc_get(&sched, r->id)->retries;
                    dblm_event("M2", "RESTART", r->id, sc_get(&sched, r->id)->retries, r->age);
                    printf("RESTART %u\n", r->id); fflush(stdout);
                } else sem_post(&slots);
            }
        }
        if (!sched.count) {
            struct timespec wake = deadline_after(50);
            pthread_cond_timedwait(&changed, &mu, &wake); continue;
        }
        unsigned id = sc_dispatch(&sched, millis());
        if (!id) { pthread_cond_wait(&changed, &mu); continue; }
        sem_post(&slots);
        runner *r = find_runner(id);
        if (!r) { sc_abort(&sched, id); continue; }
        dblm_event("M2", "RUNNING", id, r->generation, now);
        if (r->paused && r->pid > 0) { r->paused = 0; kill(r->pid, SIGCONT); }
        pthread_cond_broadcast(&changed);
        while (r->pid <= 0 && !r->finished && !atomic_load(&stopping)) pthread_cond_wait(&changed, &mu);
        struct timespec end = deadline_after(quantum * tick_ms);
        while (!r->finished && !r->yielded_block && !atomic_load(&stopping)) {
            if (sched.policy == SC_SJF) pthread_cond_wait(&changed, &mu);
            else if (pthread_cond_timedwait(&changed, &mu, &end) == ETIMEDOUT) {
                if (r->pid > 0) kill(r->pid, SIGUSR1);
                while (!r->paused && !r->finished && !r->yielded_block && !atomic_load(&stopping)) pthread_cond_wait(&changed, &mu);
                if (r->paused && !r->finished) {
                    // VIVA: the worker acknowledged its safe point before the queue changes.
                    if (sem_trywait(&slots) == 0 && sc_yield(&sched, millis()) == 0)
                        { printf("PREEMPT %u\n", id); fflush(stdout);
                          dblm_event("M2", "PREEMPT", id, r->generation, 0); }
                    break;
                }
            }
        }
        if (atomic_load(&stopping)) break;
        if (r->finished) complete_job(r);
        else if (r->yielded_block) r->yielded_block = 0;
    }
    pthread_mutex_unlock(&mu); return NULL;
}
static void add_job(unsigned id, unsigned ops, const char *script) {
    pthread_mutex_lock(&mu);
    if (nr >= SC_MAX_JOBS || sem_trywait(&slots) < 0) { puts("REJECT"); pthread_mutex_unlock(&mu); return; }
    if (sc_submit(&sched, id, ops, millis()) < 0) { sem_post(&slots); puts("REJECT"); pthread_mutex_unlock(&mu); return; }
    runner *r = &runners[nr++]; *r = (runner){.id=id, .ops=ops, .pid=-1, .hold_ms=next_hold_ms};
    next_hold_ms=0;
    r->age = sc_get(&sched, id)->start_time;
    strcpy(r->script, script);
    pthread_attr_t attr; pthread_attr_init(&attr);
    // VIVA: each runner has a bounded stack and owns its child's waitpid.
    pthread_attr_setstacksize(&attr, 256 * 1024);
    int rc = pthread_create(&r->thread, &attr, run_job, r); pthread_attr_destroy(&attr);
    if (rc) { --nr; sc_abort(&sched, id); sem_post(&slots); puts("REJECT"); }
    else { printf("READY %u\n", id); dblm_event("M2", "READY", id, ops, r->age);
        pthread_cond_broadcast(&changed); }
    fflush(stdout); pthread_mutex_unlock(&mu);
}
static void command(char *line) {
    if (!strncmp(line, "ADD ", 4)) {
        char *end;
        unsigned long id = strtoul(line + 4, &end, 10);
        while (*end == ' ') ++end;
        if (!id || id > UINT32_MAX || !*end || strlen(end) >= sizeof(runners[0].script)) { puts("REJECT"); return; }
        unsigned ops = 0; int quoted = 0;
        for (const char *p = end; *p; ++p) {
            if (*p == '\'') { if (quoted && p[1] == '\'') ++p; else quoted = !quoted; }
            else if (*p == ';' && !quoted) ++ops;
        }
        if (quoted || !ops || ops > 1000) { puts("REJECT"); return; }
        add_job((unsigned)id, ops, end);
    } else if (!strcmp(line, "MODE rr") || !strcmp(line, "MODE sjf")) {
        pthread_mutex_lock(&mu);
        sched.policy = !strcmp(line, "MODE rr") ? SC_RR : SC_SJF;
        pthread_cond_broadcast(&changed); pthread_mutex_unlock(&mu);
    } else if (!strncmp(line, "QUANTUM ", 8)) {
        unsigned value = (unsigned)strtoul(line + 8, NULL, 10);
        if (value >= 1 && value <= 1000) {
            pthread_mutex_lock(&mu); quantum = value; sched.quantum = value;
            pthread_cond_broadcast(&changed); pthread_mutex_unlock(&mu);
        }
    } else if (!strncmp(line,"RELEASE_HOLD ",13)) {
        unsigned id=(unsigned)strtoul(line+13,NULL,10);
        pthread_mutex_lock(&mu);
        runner *r=find_runner(id);
        if (r && r->pid>0) kill(r->pid,SIGWINCH);
        pthread_mutex_unlock(&mu);
    } else if (!strncmp(line,"HOLD ",5)) {
        unsigned ms=(unsigned)strtoul(line+5,NULL,10);
        if (ms<=30000) next_hold_ms=ms;
    } else if (!strncmp(line,"KILL ",5)) {
        unsigned id=(unsigned)strtoul(line+5,NULL,10);
        pthread_mutex_lock(&mu);
        runner *r=find_runner(id);
        if (r && r->pid>0 && !r->finished && !r->retired) {
            // VIVA: signal the entire group, including stopped workers and helpers.
            if (killpg(r->pid,SIGTERM)==0) {
                r->user_killed=1; killpg(r->pid,SIGCONT);
                r->paused=0; pthread_cond_broadcast(&changed);
                dblm_event("M2","KILL",id,r->generation,0);
            }
        } else if (r && !r->finished && !r->retired) {
            const sc_job *j=sc_get(&sched,id);
            if (j && j->state==SC_READY) {
                // VIVA: a queued job has no process or locks to clean up.
                if (sc_abort(&sched,id)==0) sem_post(&slots);
                r->user_killed=1; r->retired=1;
                dblm_event("M2","KILL",id,r->generation,0);
                dblm_event("M2","ABORT",id,r->generation,1);
                printf("ABORT %u\n",id); fflush(stdout); pthread_cond_broadcast(&changed);
            } else if (j && j->state==SC_RUNNING) {
                r->user_killed=1;
                dblm_event("M2","KILL",id,r->generation,0);
            }
        }
        pthread_mutex_unlock(&mu);
    } else if (!strcmp(line,"PROTECT 1") || !strcmp(line,"PROTECT 0")) {
        int value=line[8]=='1';
        pthread_mutex_lock(&mu); atomic_store(&protect_commit,value);
        for (unsigned i=0;i<nr;++i) if (runners[i].pid>0)
            kill(runners[i].pid,value?SIGUSR2:SIGURG);
        pthread_mutex_unlock(&mu);
        dblm_event("M2","PROTECT",0,value,0);
    } else if (!strncmp(line,"RECOVERY ",9)) {
        unsigned ms=0;
        if (!strcmp(line+9,"cleanup")) atomic_store(&timeout_ms,0);
        else if (sscanf(line+9,"timeout %u",&ms)==1 && ms>=2000 && ms<=5000)
            atomic_store(&timeout_ms,ms);
    } else if (!strcmp(line, "STOP")) atomic_store(&stopping, 1);
    fflush(stdout);
}
int main(int argc, char **argv) {
    sc_policy policy = SC_RR;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--tick-ms")) tick_ms = (unsigned)strtoul(argv[i+1], NULL, 10);
        else if (!strcmp(argv[i], "--quantum")) quantum = (unsigned)strtoul(argv[i+1], NULL, 10);
        else if (!strcmp(argv[i], "--policy")) policy = !strcmp(argv[i+1], "sjf") ? SC_SJF : SC_RR;
        else if (!strcmp(argv[i], "--commit-ms")) commit_ms=(unsigned)strtoul(argv[i+1],NULL,10);
        else return 2;
    }
    if (!tick_ms || tick_ms > 1000 || !quantum || quantum > 1000 || commit_ms>5000) return 2;
    // VIVA: adopt helper grandchildren if a worker dies before reaping them.
    if (prctl(PR_SET_CHILD_SUBREAPER,1)<0) return 1;
    if (sc_init(&sched, policy, quantum, SC_MAX_READY) < 0 || sem_init(&slots, 0, SC_MAX_READY) < 0) return 1;
    ssize_t n = readlink("/proc/self/exe", worker_path, sizeof(worker_path)-1);
    if (n < 0) return 1;
    worker_path[n] = 0; char *slash = strrchr(worker_path, '/');
    if (!slash || (size_t)(slash-worker_path) + sizeof("/txn_worker") > sizeof(worker_path)) return 1;
    strcpy(slash, "/txn_worker");
    struct sigaction sa = {0}; sa.sa_handler = on_stop; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) || sigaction(SIGTERM, &sa, NULL)) return 1;
    sa.sa_handler = SIG_IGN; if (sigaction(SIGPIPE, &sa, NULL)) return 1;
    if (dblm_create_fifo(FIFO_TXN_OPS) < 0) return 1;
    ops_created = 1;
    pthread_t dispatcher, reader;
    if (pthread_create(&dispatcher, NULL, dispatch, NULL) || pthread_create(&reader, NULL, fifo_reader, NULL)) return 1;
    puts("schedd ready"); fflush(stdout);
    char line[2200]; unsigned used = 0; int input = 1;
    while (!atomic_load(&stopping)) {
        struct pollfd p = {input ? STDIN_FILENO : -1, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0) continue;
        char buf[256]; ssize_t got = read(STDIN_FILENO, buf, sizeof(buf));
        if (got <= 0) { input = 0; continue; }
        for (ssize_t i = 0; i < got; ++i) {
            if (buf[i] == '\n') { line[used] = 0; command(line); used = 0; }
            else if (used + 1 < sizeof(line)) line[used++] = buf[i];
        }
    }
    pthread_mutex_lock(&mu);
    for (unsigned i = 0; i < nr; ++i) if (runners[i].pid > 0) {
        killpg(runners[i].pid, SIGKILL);
    }
    pthread_cond_broadcast(&changed); pthread_mutex_unlock(&mu);
    pthread_join(dispatcher, NULL); pthread_join(reader, NULL);
    for (unsigned i = 0; i < nr; ++i) pthread_join(runners[i].thread, NULL);
    if (ops_created) unlink(FIFO_TXN_OPS);
    sem_destroy(&slots);
    return 0;
}
