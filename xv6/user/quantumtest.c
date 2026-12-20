// G13-M2: User-space test for setquantum(pid, ticks).
// Owner: Muhammad Ehtisham (242838).
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

static void
fail(const char *msg)
{
  printf("FAIL: quantumtest: %s\n", msg);
  exit(1);
}

static void
spin_work(int q, int out_fd)
{
  int mypid = getpid();
  if (setquantum(mypid, q) != 0)
    fail("child setquantum failed");
  // Wait briefly so sibling starts too.
  pause(2);
  int start = uptime();
  volatile unsigned long work = 0;
  int last = start;
  int max_burst = 0;
  int cur_burst = 0;
  // Run until 40 ticks have elapsed, tracking uninterrupted tick progress.
  while (uptime() - start < 40) {
    work++;
    if ((work & 0x3ffff) == 0) {
      int now = uptime();
      if (now == last) {
        continue;
      } else if (now == last + 1) {
        cur_burst++;
        if (cur_burst > max_burst)
          max_burst = cur_burst;
      } else {
        // Descheduled for >= 1 tick.
        cur_burst = 0;
      }
      last = now;
    }
  }
  int result[2] = {q, max_burst};
  write(out_fd, result, sizeof(result));
  exit(0);
}

int
main(void)
{
  printf("quantumtest: starting\n");

  if (setquantum(-1, 2) != -1 || setquantum(0, 2) != -1 ||
      setquantum(getpid(), 0) != -1 || setquantum(getpid(), -3) != -1 ||
      setquantum(99999, 2) != -1)
    fail("invalid args did not return -1");
  printf("PASS: invalid arguments rejected\n");

  int p[2];
  if (pipe(p) < 0) fail("pipe failed");

  int c1 = fork();
  if (c1 == 0) {
    close(p[0]);
    spin_work(1, p[1]);
  }
  int c2 = fork();
  if (c2 == 0) {
    close(p[0]);
    spin_work(6, p[1]);
  }
  // Extra contender to encourage preemption on 1-2 CPUs.
  int c3 = fork();
  if (c3 == 0) {
    close(p[0]);
    close(p[1]);
    setquantum(getpid(), 1);
    pause(2);
    int s = uptime();
    volatile unsigned long x = 0;
    while (uptime() - s < 40) x++;
    (void)x;
    exit(0);
  }
  close(p[1]);
  int r1[2] = {0, 0}, r2[2] = {0, 0};
  if (read(p[0], r1, sizeof(r1)) != sizeof(r1) ||
      read(p[0], r2, sizeof(r2)) != sizeof(r2))
    fail("pipe read failed");
  close(p[0]);
  wait(0); wait(0); wait(0);

  int b_small = r1[0] == 1 ? r1[1] : r2[1];
  int b_large = r1[0] == 6 ? r1[1] : r2[1];
  printf("quantum=1 max_uninterrupted=%d ticks, quantum=6 max_uninterrupted=%d ticks\n",
         b_small, b_large);
  if (b_large < b_small)
    fail("larger quantum did not yield >= uninterrupted run length");
  printf("PASS: quantumtest ALL PASSED\n");
  exit(0);
}
