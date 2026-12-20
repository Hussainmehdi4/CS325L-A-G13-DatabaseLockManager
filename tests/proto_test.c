/* Owner: shared. Test fixed-size records and full pipe I/O. OS concept: pipes. */
#include "dblm_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void) {
    int p[2];
    struct dblm_message sent = {0}, received = {0};
    sent.magic = DBLM_MAGIC;
    sent.len = sizeof(sent);
    sent.type = DBLM_LOCK;
    sent.txn_id = 42;
    if (pipe(p) < 0) { perror("pipe"); return 1; }
    if (write_full(p[1], &sent, sizeof(sent)) != sizeof(sent)) return 1;
    if (close(p[1]) < 0) return 1;
    if (read_full(p[0], &received, sizeof(received)) != sizeof(received)) return 1;
    if (close(p[0]) < 0) return 1;
    if (memcmp(&sent, &received, sizeof(sent)) != 0) return 1;
    char dir[] = "/tmp/dblm-test-XXXXXX", path[128];
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    int length = snprintf(path, sizeof(path), "%s/pipe", dir);
    if (length < 0 || (size_t)length >= sizeof(path)) return 1;
    if (dblm_create_fifo(path) < 0) { perror("mkfifo"); return 1; }
    int reader = dblm_open_fifo(path, O_RDONLY);
    int writer = dblm_open_fifo(path, O_WRONLY);
    if (reader < 0 || writer < 0) { perror("open FIFO"); return 1; }
    if (write_full(writer, &sent, sizeof(sent)) != sizeof(sent) ||
        read_full(reader, &received, sizeof(received)) != sizeof(received) ||
        memcmp(&sent, &received, sizeof(sent)) != 0) return 1;
    if (close(writer) < 0 || close(reader) < 0 || unlink(path) < 0 || rmdir(dir) < 0)
        return 1;
    puts("PASS: protocol pipe round trip");
    return 0;
}
