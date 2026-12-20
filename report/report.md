# G13 Database Lock Manager — Final Lab Report

**Course**: Operating Systems Lab (CS325L-A)  
**Group**: G13  
**Project**: Database Lock Manager with Deadlock Handling, Transaction Scheduling, Query Engine & Buffer Pool, Crash-Safe Transactions, and xv6-riscv Kernel Extensions

| Member | Roll No | Module | Directory | xv6 Syscall |
|---|---|---|---|---|
| Hussain Mehdi | 242763 | Lock Manager | `module1-242763/` | `dblock(int rid, int mode)` |
| Muhammad Ehtisham | 242838 | Transaction Scheduler | `module2-242838/` | `setquantum(int pid, int ticks)` |
| Nouman Akhtar | 242748 | Query Engine & Buffer Pool | `module3-242748/` | `procstat(int pid, struct pstat *st)` |

---

## 1. Introduction

This project implements a multi-process database lock manager simulating core operating system mechanisms in Linux (C11, POSIX IPC, pthreads, signals, process groups, Qt6 GUI) alongside three kernel system calls in **xv6-riscv**. Three independent daemons (`lockd`, `schedd`, `queryd`) cooperate via fixed-size binary records sent over named FIFOs (`<= 512 bytes`, guaranteed atomic under `PIPE_BUF`), supervised by the Qt6 frontend (`dblm_gui`). An extra **Crash-Safe Transactions** feature protects committing workers against `SIGTERM`, restores before-images from an in-memory undo log before releasing locks, and reaps orphaned helper processes via `PR_SET_CHILD_SUBREAPER`.

---

## 2. System Design

### 2.1 Architecture

```mermaid
flowchart LR
  GUI["dblm_gui (Qt6)"]
  S["schedd (M2)"]
  W["txn_worker"]
  H["helper child"]
  Q["queryd (M3)"]
  QE["query_exec"]
  L["lockd (M1)"]
  LA["lm_audit"]

  GUI <-->|"stdin/stdout + event pipe"| L
  GUI <-->|"stdin/stdout + event pipe"| S
  GUI <-->|"stdin/stdout + event pipe"| Q
  S -->|"fork + pipes + killpg"| W
  W -->|"fork + lifetime pipe"| H
  W -->|"FIFO_TXN_OPS"| Q
  S -->|"FIFO_TXN_OPS (ROLLBACK)"| Q
  Q -->|"FIFO_RESULT"| S
  Q -->|"FIFO_LOCK_REQ"| L
  L -->|"FIFO_LOCK_GRANT"| Q
  L -->|"FIFO_LOCK_ABORT"| S
  L -->|"anon pipe"| LA
  Q -->|"anon pipe"| QE
```

### 2.2 Processes & Threads

| Process | Threads | Helper Child | Role |
|---|---|---|---|
| `dblm_gui` | Qt main/UI thread | — | Supervises daemons, sends control commands, consumes `M1`/`M2`/`M3` events |
| `lockd` | `main`, `listen_requests`, `detector` | `lm_audit` | Lock table, deadlock detector (`SIGALRM`), Wait-Die, FIFO replies |
| `schedd` | `main`, `dispatch`, `fifo_reader`, 1 runner thread per active txn | `txn_worker` (+ helper) | SJF/RR scheduler, preemption, crash recovery (`PR_SET_CHILD_SUBREAPER`) |
| `queryd` | `main`, request handler threads | `query_exec` | SQL parsing, buffer pool (FIFO/LRU), undo log, lock client |

### 2.3 IPC Table

| Channel | Type | Writer → Reader | Purpose |
|---|---|---|---|
| `/tmp/dblm_txn_ops` | FIFO | `txn_worker`, `schedd` → `queryd` | SQL statements & `ROLLBACK` commands |
| `/tmp/dblm_result` | FIFO | `queryd` → `schedd` | `OK`, `WAIT`, `COMMITTED`, `ROWS` |
| `/tmp/dblm_lock_req` | FIFO | `queryd` → `lockd` | `ACQUIRE`, `UNLOCK`, `CLEANUP` |
| `/tmp/dblm_lock_grant` | FIFO | `lockd` → `queryd` | Synchronous lock replies |
| `/tmp/dblm_lock_abort` | FIFO | `lockd` → `schedd` | Async deadlock/Wait-Die abort notifications |
| Audit/Exec/Worker/Event | Anonymous `pipe()` | parent ↔ child / daemons → GUI | Audit log, exec helper, worker acks, live GUI events |

### 2.4 Signal Table

| Signal | Target | Behavior |
|---|---|---|
| `SIGINT`, `SIGTERM` | All daemons & GUI | Set `stopping` flag, terminate helpers, reap children, unlink FIFOs |
| `SIGALRM` | `lockd` | Periodic 1 s tick posting `sem_t ticks` to `detector` thread |
| `SIGUSR1` | `txn_worker` | Safe-point preemption (`raise(SIGSTOP)`) |
| `SIGCONT` | `txn_worker` | Resume stopped worker when re-dispatched |
| `SIGUSR2` / `SIGURG` | `txn_worker` | Toggle `Protect commit` (`sigprocmask` blocking `SIGTERM` during `COMMIT`) |
| `SIGWINCH` | `txn_worker` | Release experiment hold window |
| `SIGPIPE` | All | Ignored (`SIG_IGN`) |

### 2.5 Synchronization Table

| Primitive | Location | Purpose |
|---|---|---|
| `pthread_mutex_t table_mu` | `lockd.c` | Guards `lm_table` state; released before FIFO/pipe writes |
| `pthread_mutex_t queue_mu` | `lockd.c` | Guards inbound request queue |
| `sem_t requests`, `ticks` | `lockd.c` | Producer-consumer queue wakeups & signal-safe timer wakeup |
| `pthread_mutex_t mu` + `pthread_cond_t changed` | `schedd.c` | Coordinates `dispatch`, `fifo_reader`, runner threads |
| `sem_t slots` | `schedd.c` | Bounds ready queue capacity (`SC_MAX_READY = 64`) |
| `struct spinlock dblock_lock` | `xv6/kernel/dblock.c` | Protects kernel lock table & per-process hold arrays |
| `struct spinlock p->lock` | `xv6/kernel/proc.c`, `trap.c`, `sysproc.c` | Protects `quantum`, `ticks_used`, `nsched`, `cpu_ticks` |

---

## 3. Module 1 — Lock Manager (Hussain Mehdi, 242763)

### Design & Algorithms
- **Data structures**: `lm_table` (`module1-242763/include/lock_table.h`) stores up to `96` resources in a `31`-bucket hash table; each `lm_resource` tracks up to `64` holders and `64` waiters with monotonic arrival sequence `seq`.
- **Resource ID**: 64-bit `lm_rid(table, key) = (table << 32) | key`, with `LM_TABLE_KEY = UINT32_MAX` for table-level locks.
- **Policies**:
  - **Deadlock Detection** (`LM_DETECT`): builds a wait-for graph (waiter→holder and waiter→earlier incompatible waiter), runs DFS cycle detection in `lm_cycle_victim()`, and aborts the youngest transaction on the cycle.
  - **Wait-Die** (`LM_WAIT_DIE`): older requester waits (`req_age < holder_age`); younger requester aborts immediately.
- **Stale FIFO recovery**: `listen_requests()` opens `FIFO_LOCK_REQ` with `O_RDWR` and checks `dblm_same_fifo()` (`st_dev`/`st_ino`) to reopen transparently if replaced.

### Experiment Graph (`graphs/m1_aborts.png`)
Over 5 repetitions per point (6-row hot set, 2–4 locks per transaction, 75% X / 25% S):
- `n=5`: Detection `2.20 ± 2.05` vs Wait-Die `11.40 ± 6.91` aborts
- `n=25`: Detection `145.60 ± 29.43` vs Wait-Die `777.60 ± 217.47` aborts
- `n=50`: Detection `675.80 ± 128.41` vs Wait-Die `4114.80 ± 883.86` aborts

Wait-Die produces roughly **5–6× more aborts** under high contention because it aborts younger conflicting transactions even without a cycle.

### xv6 Extension: `dblock(int rid, int mode)`
Implemented in `xv6/kernel/dblock.c` (`SYS_dblock = 23`), supporting release (`0`), shared (`1`), exclusive (`2`), re-entrant holds, `S→X` upgrade, and automatic release via `dblock_release_all(p)` in `kexit()`. Uses xv6's `sleep_prepare(&slot->chan); release(&dblock_lock); sleep();` to eliminate lost wakeups. User test: `xv6/user/locktest.c`.

---

## 4. Module 2 — Transaction Scheduler (Muhammad Ehtisham, 242838)

### Design & Algorithms
- **Data structures**: `sc_scheduler` (`module2-242838/include/scheduler.h`) holds up to `SC_MAX_JOBS = 1024` jobs and a bounded ready queue `SC_MAX_READY = 64`.
- **Policies**:
  - **SJF** (`SC_SJF`): non-preemptive shortest remaining burst with FIFO tie-breaking.
  - **RR** (`SC_RR`): quantum-driven preemption via `SIGUSR1` → safe-point `SIGSTOP` (`WUNTRACED`), reserving one queue slot (`external_room()`) so preempted jobs always re-enqueue.
- **Process groups**: `setpgid` called in both parent and child closes the fork race before `killpg()`.
- **Age preservation**: `sc_restart()` retains `start_time` across retries to prevent Wait-Die starvation.

### Experiment Graph (`graphs/m2_waiting.png`)
Over 5 repetitions per point (bursts 1–15 ticks, `quantum = 3`, `tick_ms = 10 ms`):
- `n=10`: SJF `239.60 ± 66.89 ms` vs RR `453.20 ± 123.45 ms`
- `n=50`: SJF `1151.00 ± 127.22 ms` vs RR `2232.64 ± 228.11 ms`
- `n=100`: SJF `2429.34 ± 212.83 ms` vs RR `3886.16 ± 213.65 ms`

SJF achieves **37–49% lower average waiting time** than RR on identical workloads.

### xv6 Extension: `setquantum(int pid, int ticks)`
Adds `quantum` (default `1`) and `ticks_used` to `struct proc`. `sys_setquantum()` (`SYS_setquantum = 24`) validates `pid > 0 && ticks > 0` under `p->lock`. In `usertrap()` (`xv6/kernel/trap.c`), timer interrupts (`which_dev == 2`) increment `ticks_used` under `p->lock` and call `yield()` only after releasing `p->lock` when `ticks_used >= quantum`. User test: `xv6/user/quantumtest.c`.

---

## 5. Module 3 — Query Engine & Buffer Pool (Nouman Akhtar, 242748)

### Design & Algorithms
- **Parser**: recursive-descent SQL parser (`module3-242748/src/parser.c`) supporting `SELECT`, `INSERT`, `UPDATE` (including arithmetic deltas `col = col +/- k`), and `DELETE`.
- **Buffer pool**: `1..32` frames (`module3-242748/src/buffer_pool.c`) with pin protection, dirty writeback, and logical clock timestamps (`loaded` for FIFO, `touched` for LRU).
- **Undo log**: `queryd` records row before-images via `qe_read_row()` and restores them via `qe_restore_row()` **before** sending `CLEANUP` to `lockd`, preventing dirty reads by waiters.

### Experiment Graph (`graphs/m3_hitratio.png`)
Over 5 repetitions per point (500 accesses: 70% locality on 5 hot pages + 30% looping scan over 12 pages):
- `2 frames`: FIFO `27.12 ± 3.10%` vs LRU `27.40 ± 3.77%`
- `4 frames`: FIFO `49.48 ± 2.05%` vs LRU `51.52 ± 2.17%`
- `8 frames`: FIFO `67.00 ± 1.40%` vs LRU `74.44 ± 1.39%`
- `16 & 32 frames`: both `97.60 ± 0.00%` (12 cold misses)

Reference 20-query, 4-frame trace (`graphs/m3_trace_check.csv`, `dblm_query_trace`): **FIFO = 8 hits / 12 misses (40.0%)**, **LRU = 7 hits / 13 misses (35.0%)** — identical across `query_core_test`, CSV, and GUI.

### xv6 Extension: `procstat(int pid, struct pstat *st)`
Defines `struct pstat` (`pid`, `state`, `sz`, `cpu_ticks`, `nsched`) in `xv6/kernel/pstat.h`. Increments `p->nsched` in `scheduler()` and `p->cpu_ticks` in `usertrap()` under `p->lock`. `sys_procstat()` (`SYS_procstat = 25`) snapshots under `p->lock`, releases `p->lock`, then safely calls `copyout()`. User test: `xv6/user/procstattest.c`.

---

## 6. Integration & Sequence Diagrams

Message format: packed `struct dblm_message` (`<= 512 bytes`, `magic = 0x44424c4d`) carrying `type`, `txn_id`, `rid`, `timestamp`, `generation`, `action`, `mode`, `status`, `rows`, and `text[384]`.

```mermaid
sequenceDiagram
  participant W as txn_worker
  participant S as schedd
  participant Q as queryd
  participant L as lockd

  Note over W,L: Normal Transaction & Lock Wait
  W->>Q: DBLM_OP (UPDATE id=1)
  Q->>L: DBLM_ACQUIRE (X, id=1)
  L-->>Q: DBLM_OK
  Q-->>S: DBLM_OK
  S-->>W: ack 'Y'
  W->>Q: DBLM_OP (COMMIT)
  Q->>L: DBLM_CLEANUP
  Q-->>S: DBLM_COMMITTED

  Note over W,L: Deadlock & Restart
  L->>S: DBLM_ABORT (victim, gen)
  S->>W: killpg(SIGTERM)
  S->>Q: ROLLBACK
  Q->>L: DBLM_CLEANUP
  S->>S: sc_restart (keeps original age)
```

---

## 7. Extra Feature — Crash-Safe Transactions

- **Protect commit**: blocks `SIGTERM` during the commit critical window using `sigprocmask(SIG_BLOCK, ...)` and restores the mask afterward. Unprotected kills roll back cleanly; committed decisions win even if the worker dies before receiving its ack.
- **Process-group cleanup**: `schedd` sets `PR_SET_CHILD_SUBREAPER` so orphaned helper descendants are killed and reaped with zero zombies.
- **Recovery benchmark (`graphs/extra_recovery.png`)**: measuring `M2 KILL → first waiter M1 GRANT` over 5 repetitions (`timeout_ms = 2000 ms`):
  - **Cleanup** (`k=2..10`): **`0.82–1.10 ms`** (stddev `0.09–0.41 ms`)
  - **Timeout** (`k=2..10`): **`2000.90–2001.12 ms`** (stddev `0.05–0.43 ms`). The gap versus cleanup is by design: the timeout baseline simply waits out the configured 2 s lock timeout and does not do extra work.
  - Also recorded `running_ms` (including surviving `HOLD` owners' RR queueing delay) drops from `448.17 ms` to `128.62 ms` for cleanup and `2446.49 ms` to `2028.75 ms` for timeout, explaining why the earlier run appeared to drift downward with `k`.

---

## 8. Testing & Verification

See Step E output logs and `docs/PHASE4_TEST_RESULTS.md` / `docs/PHASE5_TEST_RESULTS.md` for full run output:
1. Two X locks on the same row (`phase3_integration` / GUI lock conflict)
2. Opposite-order deadlock detection & restart (`phase3_integration` / GUI deadlock)
3. RR 5 transactions, quantum 3 with preemption (`phase3_integration` / GUI RR demo)
4. `kill -9` on `txn_worker` with rollback & retry (`phase5_recovery`)
5. 20 queries, 4 frames FIFO (8/12) vs LRU (7/13) (`query_core`, `m3_trace_check.csv`, GUI)
6. Closed `FIFO_LOCK_REQ` / stale FIFO handling (`stale_fifo`)
7. `Ctrl+C` shutdown with zero zombies and zero `/tmp/dblm_*` FIFOs (`clean_shutdown`, `scripts/check_clean_exit.sh`)
8. Kill during commit with `Protect commit` enabled (`phase5_recovery`)

---

## 9. Member Contributions

| Member | Roll No | Code Ownership | Commit Count |
|---|---|---|---|
| Hussain Mehdi | 242763 | `module1-242763/`, xv6 `dblock` + `locktest` | *[fill from `git shortlog -sn`]* |
| Muhammad Ehtisham | 242838 | `module2-242838/`, xv6 `setquantum` + `quantumtest` | *[fill from `git shortlog -sn`]* |
| Nouman Akhtar | 242748 | `module3-242748/`, xv6 `procstat` + `procstattest` | *[fill from `git shortlog -sn`]* |

---

## 10. Known Limitations

- In-memory database, undo log, and lock table do not survive a `queryd` crash or power loss.
- `schedd` retains up to `SC_MAX_JOBS = 1024` transaction entries per daemon lifetime.
- `SIGKILL` cannot be blocked even when `Protect commit` is enabled.
- xv6 QEMU build/boot verification requires `qemu-system-riscv` (`qemu-system-riscv64`) and `gcc-riscv64-linux-gnu`. On older Ubuntu releases the RISC-V binary was inside `qemu-system-misc`.
- Report PDF compilation requires `pandoc` + `texlive-latex-base` (or `libreoffice`) installed in Ubuntu/WSL; matplotlib plot re-rendering requires `python3-matplotlib`.
