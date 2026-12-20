/* Owner: Muhammad Ehtisham. Execute a transaction script through FIFO IPC.
 * OS concepts: process signals, pipes and named FIFOs. */
#include "dblm_proto.h"
#include <ctype.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <strings.h>
#include <time.h>
#include <sys/wait.h>
static volatile sig_atomic_t preempt;
static volatile sig_atomic_t protect_commit;
static volatile sig_atomic_t release_hold;
static void request_preempt(int sig) { (void)sig; preempt = 1; }
static void set_protection(int sig) { protect_commit = sig == SIGUSR2; }
static void end_hold(int sig) { (void)sig; release_hold=1; }
static int send_statement(int fd, uint64_t id, uint64_t age, uint64_t gen,
                          unsigned index, const char *sql) {
    struct dblm_message m = {0};
    m.magic = DBLM_MAGIC; m.len = sizeof(m); m.type = DBLM_OP;
    m.txn_id = id; m.timestamp = age; m.generation = gen; m.action = index;
    if (strlen(sql) >= sizeof(m.text)) return -1;
    strcpy(m.text, sql);
    return write_full(fd, &m, sizeof(m)) == sizeof(m) ? 0 : -1;
}
int main(int argc, char **argv) {
    if (argc != 9) return 2;
    uint64_t id = strtoull(argv[1], NULL, 10), age = strtoull(argv[2], NULL, 10);
    uint64_t gen = strtoull(argv[3], NULL, 10);
    unsigned tick = (unsigned)strtoul(argv[4], NULL, 10);
    protect_commit = atoi(argv[6]) != 0;
    unsigned commit_ms = (unsigned)strtoul(argv[7], NULL, 10);
    unsigned hold_ms = (unsigned)strtoul(argv[8], NULL, 10);
    struct sigaction sa = {0}; sa.sa_handler = request_preempt; sa.sa_flags = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, NULL) < 0) return 1;
    sa.sa_handler = set_protection;
    if (sigaction(SIGUSR2, &sa, NULL) < 0 || sigaction(SIGURG, &sa, NULL) < 0) return 1;
    sa.sa_handler=end_hold; if (sigaction(SIGWINCH,&sa,NULL)<0) return 1;
    // VIVA: unblock preemption only after installing its handler.
    sigset_t unblock; sigemptyset(&unblock); sigaddset(&unblock, SIGUSR1);
    sigaddset(&unblock,SIGUSR2); sigaddset(&unblock,SIGURG);
    if (sigprocmask(SIG_UNBLOCK, &unblock, NULL) < 0) return 1;
    int fd = -1;
    for (unsigned i = 0; fd < 0 && i < 100; ++i) {
        fd = dblm_open_fifo(FIFO_TXN_OPS, O_WRONLY);
        if (fd < 0) poll(NULL, 0, 20);
    }
    if (fd < 0) return 1;
    int lifetime[2];
    if (pipe(lifetime) < 0) { close(fd); return 1; }
    pid_t helper = fork();
    if (helper == 0) {
        close(lifetime[1]); close(fd); close(STDIN_FILENO); close(STDOUT_FILENO);
        char c; while (read(lifetime[0], &c, 1) < 0 && errno == EINTR) {}
        close(lifetime[0]); _exit(0);
    }
    close(lifetime[0]);
    if (helper < 0) { close(lifetime[1]); close(fd); return 1; }
    char helper_line[48]; int helper_len=snprintf(helper_line,sizeof(helper_line),"HELPER %ld\n",(long)helper);
    if (helper_len > 0) write_full(STDOUT_FILENO, helper_line, (size_t)helper_len);
    const char *start = argv[5], *p = start;
    unsigned index = 0; int quoted = 0;
    for (; *p; ++p) {
        if (*p == '\'') {
            if (quoted && p[1] == '\'') ++p;
            else quoted = !quoted;
        }
        if (*p != ';' || quoted) continue;
        const char *first = start, *last = p;
        while (first < last && isspace((unsigned char)*first)) ++first;
        while (last > first && isspace((unsigned char)last[-1])) --last;
        char sql[384]; size_t len = (size_t)(last-first);
        if (!len || len >= sizeof(sql)) { close(fd); return 1; }
        memcpy(sql, first, len); sql[len] = 0;
        sigset_t term, previous; int masked=0;
        int committing = !strcasecmp(sql, "COMMIT");
        if (committing) {
            if (protect_commit) {
                // VIVA: a pending SIGTERM is delivered after the commit acknowledgement.
                sigemptyset(&term); sigaddset(&term, SIGTERM);
                if (sigprocmask(SIG_BLOCK, &term, &previous) < 0) return 1;
                masked=1;
            }
            write_full(STDOUT_FILENO, "COMMITTING\n", 11);
            struct timespec delay = {commit_ms/1000, (long)(commit_ms%1000)*1000000};
            while (nanosleep(&delay, &delay) < 0 && errno == EINTR) {}
        }
        if (send_statement(fd, id, age, gen, index, sql) < 0) { close(fd); return 1; }
        // VIVA: write a small stack record so a killed worker has no stdio buffer to retain.
        char progress[32];
        int length = snprintf(progress, sizeof(progress), "OP %u\n", index++);
        if (length < 0 || (size_t)length >= sizeof(progress) ||
            write_full(STDOUT_FILENO, progress, (size_t)length) != length) { close(fd); return 1; }
        char ack; ssize_t n;
        do { n = read(STDIN_FILENO, &ack, 1); } while (n < 0 && errno == EINTR);
        if (n != 1 || ack != 'Y') { close(fd); return 1; }
        if (hold_ms && index==2) {
            // VIVA: a workload delay retains the lock across preemptions.
            struct timespec until; clock_gettime(CLOCK_MONOTONIC,&until);
            until.tv_sec+=hold_ms/1000; until.tv_nsec+=(long)(hold_ms%1000)*1000000;
            if (until.tv_nsec>=1000000000) { ++until.tv_sec; until.tv_nsec-=1000000000; }
            while (!release_hold) {
                struct timespec pause={0,10000000};
                int rc=nanosleep(&pause,NULL);
                if (preempt) { preempt=0; raise(SIGSTOP); }
                struct timespec now; clock_gettime(CLOCK_MONOTONIC,&now);
                if (now.tv_sec>until.tv_sec || (now.tv_sec==until.tv_sec && now.tv_nsec>=until.tv_nsec)) break;
                if (rc<0 && errno!=EINTR) { close(fd); return 1; }
            }
        }
        if (committing) {
            write_full(STDOUT_FILENO, "COMMIT\n", 7);
            if (masked) sigprocmask(SIG_SETMASK, &previous, NULL);
            close(lifetime[1]);
            while (waitpid(helper, NULL, 0) < 0 && errno == EINTR) {}
            close(fd); return 0;
        }
        struct timespec delay = {tick / 1000, (long)(tick % 1000) * 1000000};
        while (!preempt && nanosleep(&delay, &delay) < 0 && errno == EINTR) {}
        // VIVA: preempt only after the current statement has completed.
        if (preempt) { preempt = 0; if (raise(SIGSTOP) != 0) { close(fd); return 1; } }
        start = p + 1;
    }
    close(fd);
    while (isspace((unsigned char)*start)) ++start;
    if (quoted || *start) return 1;
    close(lifetime[1]); while (waitpid(helper, NULL, 0) < 0 && errno == EINTR) {}
    return 1;
}
