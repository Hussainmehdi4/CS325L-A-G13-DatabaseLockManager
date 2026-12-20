/* Owner: Hussain Mehdi. Audit child. OS concept: pipe input and process lifetime. */
#include "dblm_proto.h"
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
static void finish(int sig) { (void)sig; } // VIVA: drain the pipe to EOF after SIGTERM.
int main(void) {
    struct sigaction sa = {0}; sa.sa_handler = finish; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, NULL) < 0) return 1;
    sa.sa_handler = SIG_IGN;
    if (sigaction(SIGINT, &sa, NULL) < 0) return 1;
    if (mkdir("/tmp/dblm_logs", 0700) < 0 && errno != EEXIST) return 1;
    FILE *log = fopen("/tmp/dblm_logs/lock_audit.log", "a");
    if (!log) return 1;
    char line[256], stamp[32];
    while (fgets(line, sizeof(line), stdin)) {
        time_t now = time(NULL); struct tm local;
        if (!localtime_r(&now, &local) || !strftime(stamp, sizeof(stamp), "%F %T", &local)) continue;
        fprintf(log, "[%s] %s", stamp, line); fflush(log);
    }
    return fclose(log) == 0 ? 0 : 1;
}
