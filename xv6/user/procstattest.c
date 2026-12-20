// G13-M3: User-space test for procstat(pid, struct pstat *).
// Owner: Nouman Akhtar (242748).
#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/pstat.h"
#include "user/user.h"

static void
fail(const char *msg)
{
  printf("FAIL: procstattest: %s\n", msg);
  exit(1);
}

int
main(void)
{
  printf("procstattest: starting\n");

  struct pstat st, st2;
  if (procstat(-1, &st) != -1 || procstat(0, &st) != -1 || procstat(99999, &st) != -1)
    fail("invalid pid did not return -1");
  printf("PASS: invalid pid returns -1\n");

  int mypid = getpid();
  if (procstat(mypid, &st) != 0)
    fail("procstat on self failed");
  printf("self: pid=%d state=%d sz=%d cpu_ticks=%d nsched=%d\n",
         st.pid, st.state, (int)st.sz, (int)st.cpu_ticks, (int)st.nsched);
  if (st.pid != mypid || st.sz == 0 || st.nsched == 0)
    fail("self stats look invalid");
  printf("PASS: own procstat valid\n");

  int child = fork();
  if (child == 0) {
    volatile unsigned long x = 0;
    int s = uptime();
    while (uptime() - s < 25) x++;
    (void)x;
    exit(0);
  }
  pause(3);
  if (procstat(child, &st) != 0)
    fail("initial child procstat failed");
  pause(15);
  if (procstat(child, &st2) != 0)
    fail("second child procstat failed");
  wait(0);

  printf("child before: ticks=%d nsched=%d | after: ticks=%d nsched=%d\n",
         (int)st.cpu_ticks, (int)st.nsched, (int)st2.cpu_ticks, (int)st2.nsched);
  if (st2.cpu_ticks <= st.cpu_ticks && st2.nsched <= st.nsched)
    fail("busy child counters did not grow");
  printf("PASS: busy child cpu_ticks/nsched grow\n");

  printf("PASS: procstattest ALL PASSED\n");
  exit(0);
}
