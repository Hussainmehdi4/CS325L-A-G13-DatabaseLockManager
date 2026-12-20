/* Shared G13 protocol and POSIX helpers. Demonstrates FIFO IPC and checked I/O. */
#ifndef DBLM_PROTO_H
#define DBLM_PROTO_H
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/stat.h>
#include <unistd.h>

#define FIFO_TXN_OPS "/tmp/dblm_txn_ops"
#define FIFO_LOCK_REQ "/tmp/dblm_lock_req"
#define FIFO_LOCK_GRANT "/tmp/dblm_lock_grant"
#define FIFO_LOCK_ABORT "/tmp/dblm_lock_abort"
#define FIFO_RESULT "/tmp/dblm_result"
#define DBLM_MAGIC UINT32_C(0x44424c4d)

enum dblm_type { DBLM_OP = 1, DBLM_LOCK, DBLM_REPLY, DBLM_ABORT, DBLM_RESULT, DBLM_CONTROL };
enum dblm_status { DBLM_OK = 0, DBLM_WAIT, DBLM_VICTIM, DBLM_FAILED, DBLM_COMMITTED };
enum dblm_control { DBLM_DETECT = 1, DBLM_WAIT_DIE };
enum dblm_action { DBLM_ACQUIRE = 1, DBLM_UNLOCK, DBLM_CLEANUP };
enum dblm_mode { DBLM_SHARED = 1, DBLM_EXCLUSIVE };
/* VIVA: fixed-size records fit within the POSIX minimum PIPE_BUF of 512 bytes. */
struct __attribute__((packed)) dblm_message {
    uint32_t magic;
    uint16_t len;
    uint16_t type;
    uint64_t txn_id;
    uint64_t rid;
    uint64_t timestamp;
    uint64_t generation;
    uint32_t action;
    uint32_t mode;
    int32_t status;
    uint32_t rows;
    char text[384];
};
_Static_assert(sizeof(struct dblm_message) <= 512, "FIFO message too large");

/* VIVA: interrupted calls can return before transferring all requested bytes. */
static inline ssize_t read_full(int fd, void *buf, size_t count) {
    size_t done = 0;
    while (done < count) {
        ssize_t n = read(fd, (char *)buf + done, count - done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -1;
        if (n == 0) break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}
static inline ssize_t write_full(int fd, const void *buf, size_t count) {
    size_t done = 0;
    while (done < count) {
        ssize_t n = write(fd, (const char *)buf + done, count - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return (ssize_t)done;
}
/* Only replace an existing FIFO. Never unlink a regular file at the same path. */
static inline int dblm_create_fifo(const char *path) {
    struct stat st;
    if (mkfifo(path, 0600) == 0) return 0;
    if (errno != EEXIST) return -1;
    if (lstat(path, &st) < 0) return -1;
    if (!S_ISFIFO(st.st_mode)) { errno = EEXIST; return -1; }
    if (unlink(path) < 0) return -1;
    return mkfifo(path, 0600);
}
/* Nonblocking opens let callers retry startup without hanging on a missing peer. */
static inline int dblm_open_fifo(const char *path, int access_mode) {
    return open(path, access_mode | O_NONBLOCK | O_CLOEXEC);
}
static inline int dblm_same_fifo(int fd, const char *path) {
    struct stat a, b;
    return fd >= 0 && fstat(fd, &a) == 0 && stat(path, &b) == 0 &&
        a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}
static inline void dblm_log(const char *module, const char *message) {
    char path[128], stamp[32];
    time_t now = time(NULL);
    struct tm local;
    if (mkdir("/tmp/dblm_logs", 0700) < 0 && errno != EEXIST) return;
    if (!localtime_r(&now, &local)) return;
    if (!strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local)) return;
    int n = snprintf(path, sizeof(path), "/tmp/dblm_logs/%s.log", module);
    if (n < 0 || (size_t)n >= sizeof(path)) return;
    FILE *log = fopen(path, "a");
    if (log) {
        fprintf(log, "[%s] %s: %s\n", stamp, module, message);
        fclose(log);
    }
    fprintf(stderr, "[%s] %s: %s\n", stamp, module, message);
}
/* One atomic, best-effort event record on the inherited GUI pipe. */
static inline void dblm_event(const char *module, const char *event, uint64_t txn,
                              uint64_t a, uint64_t b) {
    const char *value = getenv("DBLM_EVENT_FD");
    if (!value) return;
    char *end;
    long fd = strtol(value, &end, 10);
    if (*end || fd < 0 || fd > INT_MAX) return;
    char line[160];
    int n = snprintf(line, sizeof(line), "%s %s %llu %llu %llu\n", module, event,
                     (unsigned long long)txn, (unsigned long long)a, (unsigned long long)b);
    if (n > 0 && (size_t)n < sizeof(line)) {
        int saved = errno;
        const char *reliable=getenv("DBLM_EVENT_RELIABLE");
        ssize_t ignored;
        // VIVA: a measurement reader can request retries on interrupted writes.
        do { ignored=write((int)fd,line,(size_t)n); }
        while (ignored<0 && errno==EINTR && reliable && *reliable=='1');
        (void)ignored;
        errno = saved;
    }
}
#endif
