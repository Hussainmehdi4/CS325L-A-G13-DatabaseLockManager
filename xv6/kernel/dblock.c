// G13-M1: Shared kernel lock table for dblock(rid, mode).
// Owner: Hussain Mehdi (242763).
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

#define DBLOCK_RELEASE 0
#define DBLOCK_SHARED 1
#define DBLOCK_EXCL 2

struct dblock_slot {
  int readers;     // number of distinct processes holding S
  int writer_pid;  // PID holding X, or 0 if none
  int chan;        // sleep/wakeup channel address
};

static struct spinlock dblock_lock;
static struct dblock_slot dblock_table[DBLOCK_MAX_LOCKS];

void
dblockinit(void)
{
  initlock(&dblock_lock, "dblock");
  for (int i = 0; i < DBLOCK_MAX_LOCKS; i++) {
    dblock_table[i].readers = 0;
    dblock_table[i].writer_pid = 0;
    dblock_table[i].chan = 0;
  }
}

// Find held-lock entry index for rid in p (caller holds dblock_lock).
static int
find_held(struct proc *p, int rid)
{
  for (int i = 0; i < DBLOCK_MAX_HELD; i++) {
    if (p->dblock_count[i] > 0 && p->dblock_rid[i] == rid)
      return i;
  }
  return -1;
}

// Find free held-lock entry index in p (caller holds dblock_lock).
static int
find_free_held(struct proc *p)
{
  for (int i = 0; i < DBLOCK_MAX_HELD; i++) {
    if (p->dblock_count[i] == 0)
      return i;
  }
  return -1;
}

// Release one lock slot held by p unconditionally (caller holds dblock_lock).
static void
release_entry(struct proc *p, int idx)
{
  int rid = p->dblock_rid[idx];
  int mode = p->dblock_mode[idx];
  struct dblock_slot *slot = &dblock_table[rid];

  if (mode == DBLOCK_SHARED) {
    if (slot->readers > 0)
      slot->readers--;
  } else if (mode == DBLOCK_EXCL) {
    if (slot->writer_pid == p->pid)
      slot->writer_pid = 0;
  }
  p->dblock_rid[idx] = -1;
  p->dblock_mode[idx] = 0;
  p->dblock_count[idx] = 0;
  // Wake all waiters on this resource so readers or an upgrader can recheck.
  wakeup(&slot->chan);
}

// Called from kexit() so a dying process never leaves locks held forever.
void
dblock_release_all(struct proc *p)
{
  acquire(&dblock_lock);
  for (int i = 0; i < DBLOCK_MAX_HELD; i++) {
    if (p->dblock_count[i] > 0) {
      release_entry(p, i);
    }
  }
  release(&dblock_lock);
}

// Acquire, upgrade, or release lock rid in mode (0=release, 1=S, 2=X).
int
kdblock(int rid, int mode)
{
  struct proc *p = myproc();

  if (rid < 0 || rid >= DBLOCK_MAX_LOCKS)
    return -1;
  if (mode != DBLOCK_RELEASE && mode != DBLOCK_SHARED && mode != DBLOCK_EXCL)
    return -1;

  acquire(&dblock_lock);
  int idx = find_held(p, rid);
  struct dblock_slot *slot = &dblock_table[rid];

  if (mode == DBLOCK_RELEASE) {
    if (idx < 0) {
      release(&dblock_lock);
      return -1;
    }
    p->dblock_count[idx]--;
    if (p->dblock_count[idx] == 0) {
      release_entry(p, idx);
    }
    release(&dblock_lock);
    return 0;
  }

  // Re-entrant acquisition: already holds X, or already holds S and wants S.
  if (idx >= 0) {
    if (p->dblock_mode[idx] == DBLOCK_EXCL ||
        (p->dblock_mode[idx] == DBLOCK_SHARED && mode == DBLOCK_SHARED)) {
      p->dblock_count[idx]++;
      release(&dblock_lock);
      return 0;
    }
    // Upgrade S -> X: wait until this process is the sole reader and no writer exists.
    while (slot->writer_pid != 0 || slot->readers > 1) {
      if (killed(p)) {
        release(&dblock_lock);
        return -1;
      }
      // VIVA: sleep_prepare registers the wait channel before dropping dblock_lock
      // so a concurrent wakeup cannot be lost.
      sleep_prepare(&slot->chan);
      release(&dblock_lock);
      sleep();
      acquire(&dblock_lock);
    }
    slot->readers--;
    slot->writer_pid = p->pid;
    p->dblock_mode[idx] = DBLOCK_EXCL;
    p->dblock_count[idx]++;
    release(&dblock_lock);
    return 0;
  }

  int free_idx = find_free_held(p);
  if (free_idx < 0) {
    release(&dblock_lock);
    return -1;
  }

  if (mode == DBLOCK_SHARED) {
    while (slot->writer_pid != 0) {
      if (killed(p)) {
        release(&dblock_lock);
        return -1;
      }
      sleep_prepare(&slot->chan);
      release(&dblock_lock);
      sleep();
      acquire(&dblock_lock);
    }
    slot->readers++;
  } else {
    while (slot->writer_pid != 0 || slot->readers > 0) {
      if (killed(p)) {
        release(&dblock_lock);
        return -1;
      }
      sleep_prepare(&slot->chan);
      release(&dblock_lock);
      sleep();
      acquire(&dblock_lock);
    }
    slot->writer_pid = p->pid;
  }

  p->dblock_rid[free_idx] = rid;
  p->dblock_mode[free_idx] = mode;
  p->dblock_count[free_idx] = 1;
  release(&dblock_lock);
  return 0;
}

uint64
sys_dblock(void)
{
  int rid, mode;
  argint(0, &rid);
  argint(1, &mode);
  return kdblock(rid, mode);
}
