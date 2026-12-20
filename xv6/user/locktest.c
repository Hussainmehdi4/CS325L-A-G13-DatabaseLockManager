// G13-M1: User-space test for dblock(rid, mode).
// Owner: Hussain Mehdi (242763).
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define RELEASE 0
#define SHARED  1
#define EXCL    2

static void
fail(const char *msg)
{
  printf("FAIL: locktest: %s\n", msg);
  exit(1);
}

int
main(void)
{
  printf("locktest: starting\n");

  // 1. Invalid arguments return -1.
  if (dblock(-1, EXCL) != -1 || dblock(999, SHARED) != -1 ||
      dblock(0, 9) != -1 || dblock(0, RELEASE) != -1)
    fail("invalid args did not return -1");
  printf("PASS: invalid arguments rejected\n");

  // 2. Re-entrant S and upgrade S -> X.
  if (dblock(1, SHARED) != 0) fail("first S lock failed");
  if (dblock(1, SHARED) != 0) fail("re-entrant S lock failed");
  if (dblock(1, EXCL) != 0) fail("S->X upgrade failed");
  if (dblock(1, RELEASE) != 0 || dblock(1, RELEASE) != 0 || dblock(1, RELEASE) != 0)
    fail("releasing re-entrant upgraded lock failed");
  if (dblock(1, RELEASE) != -1) fail("extra release should fail");
  printf("PASS: re-entrant S and S->X upgrade\n");

  // 3. Exclusive contention: second child must wait until first releases.
  int p[2];
  if (pipe(p) < 0) fail("pipe failed");
  int c1 = fork();
  if (c1 == 0) {
    close(p[0]);
    if (dblock(2, EXCL) != 0) fail("c1 X lock failed");
    write(p[1], "H", 1); // tell parent/c2 lock is held
    pause(15);           // hold lock for ~15 ticks
    write(p[1], "R", 1); // mark release point
    if (dblock(2, RELEASE) != 0) fail("c1 release failed");
    close(p[1]);
    exit(0);
  }
  char ch;
  read(p[0], &ch, 1);
  if (ch != 'H') fail("expected H handshake");
  int t_start = uptime();
  int c2 = fork();
  if (c2 == 0) {
    close(p[1]);
    if (dblock(2, EXCL) != 0) fail("c2 X lock failed");
    int t_got = uptime();
    if (t_got - t_start < 10)
      fail("c2 acquired X lock before c1 released");
    dblock(2, RELEASE);
    close(p[0]);
    exit(0);
  }
  wait(0);
  wait(0);
  close(p[0]);
  close(p[1]);
  printf("PASS: exclusive contention blocks second writer\n");

  // 4. Shared-Shared sharing: both children hold S concurrently.
  int pa[2], pb[2];
  if (pipe(pa) < 0 || pipe(pb) < 0) fail("pipe failed");
  int s1 = fork();
  if (s1 == 0) {
    close(pa[0]); close(pb[1]);
    if (dblock(3, SHARED) != 0) fail("s1 S lock failed");
    write(pa[1], "1", 1);
    read(pb[0], &ch, 1); // waits until s2 also holds S
    dblock(3, RELEASE);
    exit(0);
  }
  int s2 = fork();
  if (s2 == 0) {
    close(pa[1]); close(pb[0]);
    if (dblock(3, SHARED) != 0) fail("s2 S lock failed");
    read(pa[0], &ch, 1); // s1 must already hold S
    write(pb[1], "2", 1);
    dblock(3, RELEASE);
    exit(0);
  }
  wait(0);
  wait(0);
  close(pa[0]); close(pa[1]); close(pb[0]); close(pb[1]);
  printf("PASS: shared-shared concurrency\n");

  // 5. Child exits holding X lock -> waiting parent wakes cleanly.
  int ep[2];
  if (pipe(ep) < 0) fail("pipe failed");
  int holder = fork();
  if (holder == 0) {
    close(ep[0]);
    if (dblock(4, EXCL) != 0) fail("holder X lock failed");
    write(ep[1], "L", 1);
    pause(5);
    // intentionally exit WITHOUT calling dblock(4, RELEASE)
    exit(0);
  }
  close(ep[1]);
  read(ep[0], &ch, 1);
  close(ep[0]);
  if (dblock(4, EXCL) != 0) fail("parent blocked forever after holder exit");
  dblock(4, RELEASE);
  wait(0);
  printf("PASS: lock released on exit() wakes waiter\n");

  printf("PASS: locktest ALL PASSED\n");
  exit(0);
}
