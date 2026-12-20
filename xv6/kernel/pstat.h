// G13-M3: User-visible process statistics struct for procstat().
// Owner: Nouman Akhtar (242748).
#ifndef XV6_PSTAT_H
#define XV6_PSTAT_H

struct pstat {
  int pid;
  int state;
  uint64 sz;
  uint64 cpu_ticks;
  uint64 nsched;
};

#endif
