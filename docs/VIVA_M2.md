# VIVA Cheat-Sheet — Module 2: Transaction Scheduler (Muhammad Ehtisham, 242838)

## Key Functions (File & Purpose)

| Function | File | What it does |
|---|---|---|
| `sc_init()` | `module2-242838/src/scheduler.c` | Initializes bounded ready queue (`SC_MAX_READY = 64`), policy (`SC_RR` / `SC_SJF`), and quantum. |
| `external_room()` | `module2-242838/src/scheduler.c` | Reserves 1 slot in RR mode when a job is running so a preempted job can always re-enqueue. |
| `sc_dispatch()` | `module2-242838/src/scheduler.c` | Pops head for RR, or scans for shortest `remaining` (strict `<` preserves FIFO tie-break) for SJF; accumulates `wait_total`. |
| `sc_tick()` | `module2-242838/src/scheduler.c` | Decrements `remaining`, increments `slice`; returns `1` on completion or RR quantum expiry. |
| `sc_block()` / `sc_unblock()` | `module2-242838/src/scheduler.c` | Frees CPU slot on lock `WAIT`; re-enqueues when `queryd` sends the reply. |
| `sc_restart()` | `module2-242838/src/scheduler.c` | Increments retry count while **retaining original `start_time`** (age) for Wait-Die starvation freedom. |
| `spawn_worker()` | `module2-242838/src/schedd.c` | Forks `txn_worker`, calls `setpgid` in **both** parent and child (closes race), connects stdin/stdout pipes. |
| `dispatch()` | `module2-242838/src/schedd.c` | Dispatches jobs, waits `quantum * tick_ms` in RR, sends `SIGUSR1`, waits for safe-point `SIGSTOP` (`WUNTRACED`), then yields. |
| `sys_setquantum()` / `usertrap()` | `xv6/kernel/sysproc.c`, `xv6/kernel/trap.c` | Validates `pid > 0 && ticks > 0`, sets `p->quantum` under `p->lock`; `usertrap()` yields only when `ticks_used >= quantum`. |

## Extra Feature (Crash-Safe Transactions)
- `prctl(PR_SET_CHILD_SUBREAPER, 1)` lets `schedd` adopt and reap any orphaned `txn_worker` helper grandchildren (`killpg` + `waitpid(-pid, ...)`).
- `Protect commit`: sends `SIGUSR2`/`SIGURG` to workers; during `COMMIT`, a protected worker masks `SIGTERM` with `sigprocmask(SIG_BLOCK, ...)`, restores it after `COMMIT\n`, so a pending `SIGTERM` fires only after commit completes. `SIGKILL` can never be blocked.
- User kills set `user_killed = 1` (no auto-restart); unexpected crashes (e.g., external `SIGKILL`) roll back and retry with original age and exponential backoff (`100ms << retries`).

## "How would you change X?"

- **Change quantum handling (e.g., dynamic/MLFQ quantum)**: In `xv6/kernel/trap.c` (`usertrap()`), adjust `p->quantum` when `p->ticks_used >= p->quantum` (e.g., double it up to a cap). In `schedd.c`, compute `deadline_after(r->quantum * tick_ms)` per runner instead of a global `quantum`.
- **Change tick length**: Pass `--tick-ms <N>` to `schedd` (`main()` validates `1..1000 ms`); in xv6, change the interval passed to `w_stimecmp(r_time() + interval)` in `clockintr()` (`xv6/kernel/trap.c`).
- **Switch SJF to preemptive SRTF**: In `sc_submit()` / `sc_unblock()` (`scheduler.c`), when `policy == SC_SJF` and the newly arrived job has strictly smaller `remaining` than `sched.jobs[sched.running].remaining`, yield the running job and dispatch the shorter one.
- **Why `setpgid` in both parent and child?**: Eliminates the fork race where `schedd` might call `killpg(pid, ...)` before the child executes `setpgid(0, 0)`.
- **Why `yield()` after `release(&p->lock)` in `usertrap()`?**: `yield()` itself calls `acquire(&p->lock)` — calling it while holding `p->lock` would panic/deadlock.
