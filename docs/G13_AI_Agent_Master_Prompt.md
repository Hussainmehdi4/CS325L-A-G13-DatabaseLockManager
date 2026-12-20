# MASTER PROMPT — G13 "Database Lock Manager" (OS Lab Semester Project)

> Paste this whole file into your IDE AI agent (Cursor / Copilot Agent / Cline / Claude Code, etc.) as the first message, or save it in the repo root as `AGENT_BRIEF.md` and tell the agent to read it first.

---

## 0. YOUR ROLE AND THE GOAL

You are a senior systems engineer and OS-course mentor. You will build, with me, a complete **semester-level Operating Systems lab project** called **Database Lock Manager** (Group G13, BSCS Section V-A, course code CS325L-A). It is a simulated database engine that demonstrates how concurrent transactions are kept correct by locking. It combines:

- a **Linux user-space system** in C/C++ with a **Qt GUI** (processes, pipes, FIFOs, signals, POSIX threads, mutexes, semaphores, scheduling and replacement algorithms), and
- a set of **xv6 kernel modifications** (new system calls and kernel changes with user test programs),
- plus a group **extra feature** (Crash-Safe Transactions), **experiments with graphs**, a **final report**, and a clean **Git history**.

This is graded in a live 15-minute demo plus an individual viva where every member must explain every line of their own module. So the code must be **readable, modest in cleverness, heavily commented where OS concepts are used, and easy to explain**. Prefer plain C-style POSIX code over fancy abstractions. Do not use libraries that hide the OS mechanisms being graded (no `std::thread` instead of pthreads, no `QProcess`/`QThread` in place of `fork`/`exec`/`pthread` for the engine modules, no Boost.Interprocess, no Python subprocess wrappers for the core logic).

**Hard integrity rules (non-negotiable):**
1. All code must be original. Do not paste code from the internet, other repos or tutorials. Write it fresh and explain it in comments.
2. Do **not** fabricate Git authorship or dates. Never set fake `GIT_AUTHOR_DATE`, never commit under someone else's name, never rewrite pushed history (no `push --force`, no rebase/squash of pushed commits). You prepare the work in small module-scoped steps and suggest commit messages; the **owning member commits it from their own account** (see Section 14).
3. Every module must stay **inside its own folder**. Cross-module communication happens **only** through the FIFOs/pipes/signals specified below, never by including each other's source files or sharing memory between modules (only the shared message-header file is allowed, see Section 4).

---

## 1. TEAM AND MODULE OWNERSHIP

| Member | Name | Reg. No. | Module | Folder |
|---|---|---|---|---|
| Member 1 | Hussain Mehdi | 242763 | Lock Manager | `module1-242763/` |
| Member 2 | Muhammad Ehtisham | 242838 | Transaction Scheduler | `module2-242838/` |
| Member 3 | Nouman Akhtar | 242748 | Query Engine | `module3-242748/` |

Each member also owns, inside their module: their GUI panel (M7), their experiment (M6), their xv6 syscall + kernel change + test program, and their part of the extra feature.

---

## 2. PROJECT OVERVIEW

The user submits transactions from a Qt GUI. The **Transaction Scheduler (M2)** orders and dispatches them. The **Query Engine (M3)** parses and runs their SELECT/INSERT/UPDATE/DELETE on **in-memory tables** through a **buffer pool**, taking row locks from the **Lock Manager (M1)** first. The Lock Manager grants shared (S) and exclusive (X) locks on rows and tables, keeps wait queues, and **detects/prevents deadlocks**. Students and instructors must be able to **watch locking, deadlocks, scheduling and buffer replacement happen live** and **compare the algorithms**.

### Architecture (from the specification diagram)

```
┌──────────────────── Shared Qt Main Window (one process, one tab per module) ────────────────────┐
│  M7 Transactions tab (M2)      M7 Lock Table tab (M1)        M7 Query Console tab (M3)          │
└───────▲──────────────────────────────▲─────────────────────────────────▲──────────────────────┘
        │ pipe/queue → GUI             │ pipe → GUI                      │ pipe/queue → GUI
┌───────┴──────────┐   FIFO lock_abort   ┌─────────────────────────┐   FIFO lock_req / lock_grant   ┌──────────────────┐
│ M2 Txn Scheduler │◄────────────────────┤ M1 Lock Manager         │◄──────────────────────────────►│ M3 Query Engine  │
│ dispatcher +     │   (M1 → M2)         │ listener + detector     │   (M3→M1 req, M1→M3 grant)     │ thread pool +    │
│ runner threads   │                     │ (detached) threads      │                                │ buffer pool      │
│ SJF vs RR        │                     │ S/X lock table,         │                                │ FIFO vs LRU      │
│ child: txn_worker│                     │ wait-for graph          │                                │ child: query_exec│
│ (fork+exec)      │                     │ child: lm_audit         │                                │ (fork+exec)      │
│                  ├────FIFO txn_ops────────────────────────────────────────────────────────────────►                  │
│                  ◄────FIFO result─────────────────────────────────────────────────────────────────┤                  │
└──────────────────┘   (M2 → M3: txn id, op, table, key)   (M3 → M2: txn id, status, rows)           └──────────────────┘
solid arrow = named FIFO · dashed = pipe/thread-safe queue to GUI · child boxes = processes created with fork+exec
SIGINT → all modules stop, FIFOs unlinked
```

---

## 3. TECHNOLOGY DECISIONS (follow unless impossible; if you must deviate, say so and why)

- **OS/target:** Ubuntu 22.04/24.04 (native or VM/WSL2 with a Qt-capable display). Must build on a university lab Linux machine.
- **Language:** C for all OS-mechanism code (processes, FIFOs, signals, threads, sync). **C++17 + Qt 5 or Qt 6 (Widgets)** only for the GUI layer and for glue where unavoidable. State which Qt version you use in the README and keep the code compatible.
- **Build:** `CMakeLists.txt` at the root that builds (a) each module as its own library/executable target, (b) the helper child programs `lm_audit`, `txn_worker`, `query_exec`, and (c) the Qt GUI app. Also provide a top-level `Makefile` with convenience targets: `make all`, `make run`, `make test`, `make clean`, `make experiments`, `make xv6` (see Section 11).
- **xv6:** Use **xv6-riscv** (MIT) in QEMU (`make qemu`). The spec mentions `usertrap()`, which is the RISC-V version. Put the original source in `xv6/` in a single first commit with the message `xv6: original source`.
- **Threads:** POSIX threads only (`pthread_create`, `pthread_attr_*`, `pthread_mutex_*`). Semaphores: POSIX unnamed semaphores (`sem_init`, `sem_wait`, `sem_post`).
- **Compile flags:** `-Wall -Wextra -Wpedantic -g`, and keep the code warning-free. Provide an ASan/TSan build option (`-DSANITIZE=address|thread`).
- **Layout of processes:** The Qt GUI is **one process**. Each module runs as its **own daemon-like process** (`lockd`, `schedd`, `queryd`) started by the GUI launcher (via `fork`+`exec`), so the FIFOs between modules are genuinely inter-process. The GUI talks to each module through a **pipe** (module → GUI event stream) and a control pipe/FIFO (GUI → module commands). If you decide to keep modules as threads in one process instead, you must justify it, because the spec explicitly requires inter-process FIFOs, `waitpid`, and SIGINT cleanup across modules. **Default: separate processes.**

---

## 4. SHARED CONTRACT FILE (the only shared source file)

Create `common/dblm_proto.h` (committed in a shared folder `common/`, with both of the layout rules in Section 13 satisfied). It defines **fixed-size, binary, packed structs** (use `__attribute__((packed))` or fixed-width types and a `magic`/`len` header) and the FIFO paths. Because FIFO writes up to `PIPE_BUF` (4096 B) are atomic, **every message must be ≤ 512 bytes** so multiple writers never interleave. Provide helpers `read_full()`/`write_full()` that loop on short reads/writes and handle `EINTR`.

FIFO paths (exactly as specified):

| Constant | Path | Direction | Payload |
|---|---|---|---|
| `FIFO_TXN_OPS` | `/tmp/dblm_txn_ops` | M2 → M3 | `txn_id`, `op` (SELECT/INSERT/UPDATE/DELETE), `table`, `row_key` (+ value/SQL text) |
| `FIFO_LOCK_REQ` | `/tmp/dblm_lock_req` | M3 → M1 | `txn_id`, `row_id`, `mode` (S/X), `action` (LOCK/UNLOCK) |
| `FIFO_LOCK_GRANT` | `/tmp/dblm_lock_grant` | M1 → M3 | `txn_id`, `result` (GRANT / WAIT / ABORT) |
| `FIFO_LOCK_ABORT` | `/tmp/dblm_lock_abort` | M1 → M2 | deadlock **victim `txn_id`** (scheduler restarts it) |
| `FIFO_RESULT` | `/tmp/dblm_result` | M3 → M2 | `txn_id`, `status` (done/failed), `rows_returned` (+ optional row data) |

**FIFO creator/reader/unlinker (exactly as specified, implement this ownership):**

| FIFO | Created by | Read by | Written by | Unlinked on exit by |
|---|---|---|---|---|
| `lock_req` | M3 | M1 | M3 | M3 (and tolerated if already gone) |
| `lock_grant` | M1 | M3 | M1 | M1 |
| `lock_abort` | M1 | M2 | M1 | M1 |
| `txn_ops` | M2 | M3 | M2 | M2 |
| `result` | M3 | M2 | M3 | M3 |

Rules for FIFO handling (this is graded, do it carefully):
- Create with `mkfifo(path, 0600)`; tolerate `EEXIST` (stale FIFO from a previous crash → `unlink` and recreate).
- Opening order must avoid deadlock at startup. Use `O_RDWR` on the reader side or `O_NONBLOCK` + retry so that a reader/writer start-order race never hangs the program. Document the chosen open protocol in a comment block.
- A message type may need a `WAIT` reply: when M1 replies `WAIT`, M3 blocks that query until a later `GRANT`/`ABORT` for the same `txn_id` arrives. Because there is one `lock_grant` FIFO, M3 needs a **demultiplexer** (a reader thread that routes grants to the waiting query thread by `txn_id`, using a mutex + condition variable or per-request semaphore).
- Handle the **"FIFO closed while running"** case (Test case: *Close lock_req FIFO while engine is running → engine reports an error, no crash, no hang*): handle `SIGPIPE` (ignore it and check `EPIPE`), handle `read()==0` (EOF), report the error to the GUI, and put the engine into a degraded-but-alive state (queries return `failed`).

Error handling convention: every syscall return value is checked; use `perror`-style logging with the module name and a timestamp to a per-module log file in `/tmp/dblm_logs/` and also stream it to the GUI.

---

## 5. MEMBER 1 — LOCK MANAGER (`module1-242763/`, Hussain Mehdi 242763)

### 5.1 Feature
- Grants/denies **shared (S)** and **exclusive (X)** locks on **rows and tables**. Resource id encoding: `rid = (table_id << 32) | row_key`, with a reserved `row_key = 0xFFFFFFFF` meaning "the table itself". A table-level X lock conflicts with any row lock in that table, and a table-level S lock conflicts with any row-level X lock (document this simple hierarchy rule in code).
- Compatibility: S–S compatible; S–X, X–S, X–X conflict. Support **lock upgrade (S→X)** by the same txn and **re-entrant** requests (idempotent if already held in an equal/stronger mode).
- Keeps the **lock table** (hash table keyed by `rid`: holders list, FIFO **wait queue**), per-transaction **held-locks list**, and the **wait-for graph (WFG)**.
- **Grant policy:** FIFO queue fairness (a new S request must not jump over a waiting X request) — document it.
- **Deadlock handling, two selectable algorithms (M6):**
  1. **Deadlock detection** — build the WFG from the lock table (edge Ti → Tj when Ti waits for a lock held by Tj), find cycles with DFS, choose a **victim** (policy: youngest txn / least locks held; document), release the victim's locks, wake waiters, send `ABORT` to M3 and the victim id on `lock_abort` to M2.
  2. **Wait-Die prevention** — each txn has a start timestamp (priority = age). If requester is **older** than the holder it **waits**; if **younger** it **dies** (gets `ABORT` immediately, restarted by M2 with the **same** timestamp to avoid starvation).
  The algorithm is chosen at runtime from the GUI (control command), and the mode in force is shown in the panel.

### 5.2 Processes (M1 Processes)
- Child process **`lm_audit`** started with `fork` + `exec` (`execv` of a separate program `lm_audit`).
- It receives every lock event (GRANT, WAIT, RELEASE, ABORT, DEADLOCK_FOUND, VICTIM, UPGRADE, CLEANUP) and writes it to an **audit log** file (`/tmp/dblm_logs/lock_audit.log`) with a timestamp.
- Parent **reaps with `waitpid`**; no zombies. Handle the case where `lm_audit` dies unexpectedly (restart it or log and continue).

### 5.3 IPC (M2 IPC row)
- **Pipe `lockd → lm_audit`** carrying lock-event records.
- **FIFO `lock_req`: M3 → M1** — M1 *reads* (it does not create it; M3 creates it).
- **FIFO `lock_grant`: M1 → M3** — M1 creates and writes.
- **FIFO `lock_abort`: M1 → M2** — M1 creates and writes. **All FIFOs M1 created are unlinked on exit.**
- Plus a pipe/queue to the GUI carrying lock-table snapshots/events, and a control channel for GUI commands (switch algorithm, force deadlock check, dump).

### 5.4 Signals (M3 Signals row)
- **`SIGALRM` handler: a 1-second tick** (`setitimer` or `alarm` re-armed) **that triggers the deadlock check** (the handler must be async-signal-safe: only set a `volatile sig_atomic_t` flag and/or `sem_post` on the detector's semaphore; do the real work in the detector thread).
- **`SIGINT`**: stop threads, `kill` the `lm_audit` child (and `waitpid` it), unlink created FIFOs, flush logs, exit cleanly. Use `sigaction`, not `signal`.

### 5.5 Threads (M4)
- **Listener thread**: blocks on `read` of `lock_req`, decodes requests, processes them against the lock table.
- **Detector thread, created detached** (`pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED)`): wakes on the 1 s tick, runs cycle detection (only in detection mode).
- Main thread: setup, signal setup, GUI/control channel, shutdown coordination. Use a `volatile sig_atomic_t g_shutdown` flag and make threads exit cleanly (a detached thread cannot be joined — use a shutdown flag + a final semaphore/condition to make sure it exited before freeing shared state).

### 5.6 Synchronization (M5)
- **Mutex** protecting the **lock table + wait-for graph** (document lock ordering; never hold it while doing blocking FIFO writes if avoidable — copy the reply out and write after unlocking).
- **Counting semaphore** that **counts queued lock requests** (the listener `sem_post`s per request and a processor loop `sem_wait`s, or equivalent; document the producer/consumer relationship).

### 5.7 Algorithm experiment (M6): Detection vs. Wait-Die
- **x:** number of concurrent transactions, **5–50** (e.g. 5, 10, 15, … 50).
- **y:** **number of aborted transactions**.
- Reproducible workload generator (seeded RNG) where transactions lock 2–4 rows from a small hot set in random order to induce contention. Run both algorithms for each x, repeat ≥ 5 times, report mean (± stddev). Write `graphs/m1_aborts.csv` and a PNG `graphs/m1_aborts.png` (two lines, labelled axes, legend). Discuss in the report why Wait-Die aborts more (restarts unnecessarily) while detection aborts only real cycles.

### 5.8 GUI panel (M7): "Lock Table" tab
- Table view: for each row/table resource → holders (txn, mode) and waiting queue (txn, mode), with colour coding (green = held, amber = waiting).
- **Wait-for graph drawing** (nodes = txns, edges = waits), with the **deadlock victim highlighted** (red) when a cycle is found.
- **Selector**: Deadlock Detection ↔ Wait-Die (radio buttons).
- Counters: grants, waits, aborts, deadlocks found; scrolling lock-event log.

### 5.9 xv6 part
- **Syscall `int dblock(int rid, int mode)`**: S/X lock on a kernel **resource id**; **`mode 0` releases**. Define `mode`: 0 = release, 1 = shared, 2 = exclusive (document in `user/user.h`).
- Kernel change: **process lifecycle** — `exit()` **releases all locks held by the process and wakes waiters**. Implement a kernel lock table (fixed array of resources, guarded by a spinlock; waiters use `sleep()`/`wakeup()` on the resource; avoid lost-wakeup by using the proper lock in `sleep`). Track per-process held locks (e.g. an array in `struct proc`). Return -1 on invalid args, and handle re-entrancy/upgrade.
- Test program **`user/locktest.c`**: forks children that contend for the same `rid` in X mode (second waits until first releases), S–S sharing, and a child that **exits while holding a lock** (proves exit releases & wakes waiters). Print clear PASS/FAIL lines.

---

## 6. MEMBER 2 — TRANSACTION SCHEDULER (`module2-242838/`, Muhammad Ehtisham)

### 6.1 Feature
- **Accepts transactions** (from the GUI: a transaction is an ordered operation script, e.g. `BEGIN; UPDATE accounts SET bal=bal-50 WHERE id=1; UPDATE accounts SET bal=bal+50 WHERE id=2; COMMIT;`), **queues them** in a bounded ready queue, and **dispatches by policy**.
- **Restarts transactions aborted as deadlock victims** (reads `lock_abort`, re-enqueues the txn with a retry counter and bounded exponential backoff; for Wait-Die keep the original timestamp).
- Maintains each txn's state machine: `NEW → READY → RUNNING → (BLOCKED) → COMMITTED | ABORTED → (RESTARTED)`.
- Transaction "burst/job length" for SJF = number of operations in the script (or estimated cost) — document the choice.

### 6.2 Processes
- A **`txn_worker` child process per transaction**, created with **`fork` + `exec`**. It **executes the transaction's operation script**: reads ops (from argv/pipe), sends each op to M3 through `txn_ops`, waits for the result, and reports progress.
- Children are **reaped with `waitpid`** (SIGCHLD handler or reaper thread); **no zombies**. Test case: *`kill -9` on a txn_worker → zombie reaped, txn marked aborted and restarted.* Distinguish exit status/signal with `WIFEXITED/WIFSIGNALED`.

### 6.3 IPC
- **Pipe `txn_worker → scheduler`**: progress messages and the commit message.
- **FIFO `txn_ops`: M2 → M3** — M2 **creates** it and writes.
- **FIFO `lock_abort`: M1 → M2** — M2 reads.
- **FIFO `result`: M3 → M2** — M2 reads; **M2 unlinks `txn_ops` on exit**.
- Pipe/queue to GUI for state, Gantt events and counters.

### 6.4 Signals
- **`SIGUSR1`**: the scheduler **preempts a worker at the end of its quantum** by sending `SIGUSR1` (`kill(pid, SIGUSR1)`); the worker's **handler sets a flag so it pauses after the current op** (it must not stop mid-op while holding critical state). Resume with `SIGCONT` or a pipe token — document clearly. Under RR, the preempted txn goes to the tail of the ready queue.
- **`SIGINT`**: clean shutdown of all workers (send `SIGTERM`/kill, `waitpid` each, unlink FIFO, free resources).
- Use `sigaction` with `SA_RESTART` where appropriate; keep handlers async-signal-safe.

### 6.5 Threads
- **Dispatcher thread**: picks the next txn from the ready queue by policy and starts/resumes a worker.
- **Runner threads (one per active transaction)** each created with a **256 KB stack** via `pthread_attr_setstacksize(&attr, 256*1024)`; a runner owns one `txn_worker` child (fork/exec, supervises it, `waitpid`s it, forwards its progress, handles quantum timing).

### 6.6 Synchronization
- **Semaphore**: counts **free slots of the bounded ready queue** (`sem_wait` before enqueue, `sem_post` after dequeue). Also a items-available semaphore for the dispatcher.
- **Mutex**: protects the **ready queue + wait-time statistics**.

### 6.7 Algorithm experiment: SJF vs Round Robin
- **x:** number of transactions **10–100**. **y:** **average waiting time (ms)** (waiting time = time spent READY not running). Quantum configurable (default 3 ticks, 1 tick = e.g. 100 ms; make it a constant). Both policies, ≥5 repeats, same seeded workloads. Output `graphs/m2_waiting.csv` and `graphs/m2_waiting.png`. Discuss SJF (optimal avg wait, starvation risk, needs job-length knowledge) vs RR (fairness, context-switch overhead).

### 6.8 GUI panel: "Transactions" tab
- Ready-queue view, per-txn **state table**, a live **Gantt chart** (time on x, txn on y, coloured blocks for running slices, markers for preemption by SIGUSR1/abort/restart), **Add transaction** dialog/form (script text box + a few templates, "add 10 random"), **policy selector SJF/RR** and **quantum** spinbox, avg-wait readout.

### 6.9 xv6 part
- **Syscall `int setquantum(int pid, int ticks)`**: sets the CPU time slice of a process (validate pid exists and ticks > 0; add `int quantum;` and `int ticks_used;` to `struct proc`, default e.g. 1 or a global default).
- Kernel change: **trap handling** — in `usertrap()`, on a timer interrupt (`which_dev == 2`), **yield only after the process has used up its quantum** (increment `ticks_used`; yield when `ticks_used >= quantum`, then reset). Be careful with locking (`p->lock`).
- Test **`user/quantumtest.c`**: spawn CPU-bound children with different quanta, measure (using `uptime()` / `procstat`-style counters or a shared counter via pipes) that a larger quantum gives longer uninterrupted runs; print PASS/FAIL.

---

## 7. MEMBER 3 — QUERY ENGINE (`module3-242748/`, Nouman Akhtar)

### 7.1 Feature
- **Parses `SELECT / INSERT / UPDATE / DELETE`** (hand-written recursive-descent or simple tokenizer; supported subset: `SELECT cols|* FROM t [WHERE col = val]`, `INSERT INTO t VALUES (...)`, `UPDATE t SET col = val [WHERE key = val]`, `DELETE FROM t WHERE key = val`; integer and short string types; report syntax errors clearly to the GUI). No SQL library.
- **Runs them on in-memory tables through a buffer pool**: tables are stored as pages (fixed-size, e.g. 4 KB with N rows per page) in a simulated "disk" array; the **buffer pool** has a fixed number of frames, with page table/page list, pin counts, dirty bits, and a configurable **page replacement policy FIFO vs LRU**. A simulated disk-read latency (e.g. `usleep(2000)`) on a miss makes hits/misses visible and measurable.
- **Takes locks from M1 first**: before touching a row, the engine sends `LOCK(txn, rid, S/X)` on `lock_req`, then waits for `GRANT` on `lock_grant` (on `WAIT` it blocks; on `ABORT` it undoes work, reports `failed` to M2). Strict 2PL: locks held until commit/abort, then `UNLOCK` for all.
- Seed tables (`accounts`, `employees`, `inventory`) with sample data from a `.csv`/init script so the demo works instantly.
- Reads transaction operations from `txn_ops`, returns **result rows and status** to M2 on `result`.

### 7.2 Processes
- **`query_exec` child process per query**, created with **`fork` + `exec`**. It executes the physical operation and **returns result rows to the engine through a pipe**. (Design decision for you to implement and comment: the engine thread does parsing/locking/buffer-pool access, then spawns `query_exec` with the already-resolved plan/page data via pipe or argv; `query_exec` formats/filters rows and writes the rows back on its stdout pipe.)
- **Reaped with `waitpid` — no zombies.** The engine installs a **`SIGCHLD` handler that reaps finished `query_exec` children (loop `waitpid(-1, &st, WNOHANG)`) and marks the query done** (handler only sets state through async-signal-safe means, e.g. writes a byte to a self-pipe or sets a flag; the worker thread completes the query).

### 7.3 IPC
- **Pipe `query_exec → engine`** (result rows).
- **FIFO `txn_ops` (M2→M3): M3 reads.**
- **FIFO `lock_req` (M3→M1): M3 creates and writes.**
- **FIFO `lock_grant` (M1→M3): M3 reads.**
- **FIFO `result` (M3→M2): M3 creates and writes; unlinked on exit.**
- Pipe/queue to the GUI for the console output and buffer-pool events.

### 7.4 Signals
- **`SIGCHLD`** handler as above. **`SIGINT`** clean shutdown (stop workers, wait for children, unlink the FIFOs M3 created: `lock_req`, `result`).

### 7.5 Threads
- **Worker pool of 3 threads** consuming queries, plus a **statistics thread** (periodically computes hit ratio, throughput, and pushes to GUI).
- Workers use **`SCHED_RR`** via `pthread_attr_setschedpolicy` (with `pthread_attr_setinheritsched(PTHREAD_EXPLICIT_SCHED)` and a priority); **fall back to the default policy if not permitted** (`EPERM` when not root) — detect, log the fallback once, and show the effective policy in the GUI.

### 7.6 Synchronization
- **Semaphore: limits concurrent queries** (initial value = e.g. 3 or configurable).
- **Mutex: protects buffer-pool frames + page list.** Use a per-pool mutex (and optionally per-frame pin count) — document the lock hierarchy relative to M1's calls so no deadlock is possible between the buffer-pool mutex and the lock-wait (never wait for a row lock while holding the pool mutex).

### 7.7 Algorithm experiment: FIFO vs LRU
- **x:** **buffer pool size 2–32 frames** (2, 4, 8, 16, 32). **y:** **page hit ratio (%)**. Use a fixed reproducible query trace (e.g. skewed/locality-heavy access plus a looping scan to show where LRU/FIFO differ); also include a 20-query/4-frame deterministic trace for the unit test. Output `graphs/m3_hitratio.csv` + `graphs/m3_hitratio.png`. The GUI hit/miss counters **must match** the graph for the same trace (spec test).

### 7.8 GUI panel: "Query Console" tab
- **SQL input** box (+ Run button, history), **result grid** (QTableView), **buffer-pool frame map** (grid of frames showing page id, dirty/pinned, last access, highlighting hit/miss/evicted), **hit/miss counters** and hit ratio, replacement policy selector (FIFO/LRU), pool size spinbox, and "Run trace" button for the experiment.

### 7.9 xv6 part
- **Syscall `int procstat(int pid, struct pstat *st)`** returns **state, memory size, CPU ticks, times scheduled** (copy out safely with `copyout`; define `struct pstat` in a shared header `kernel/pstat.h` used by both kernel and user).
- Kernel change: **`scheduler()` counts how often and how long each process runs** (new fields in `struct proc`: e.g. `nsched`, `cpu_ticks`); update them correctly under `p->lock`.
- Test **`user/procstattest.c`**: check own stats, a busy child's CPU ticks grow, `nsched` increases, invalid pid returns -1.

---

## 8. INTEGRATION (Section 4 of the spec, implement all flows)

End-to-end happy path for one transaction:
1. GUI → M2: add txn script. M2 queues it (SJF/RR), dispatcher starts a `txn_worker` (fork+exec) in its own process group.
2. `txn_worker` sends each op: M2 writes `(txn_id, op, table, key)` to **`txn_ops`** → M3 reads it.
3. M3 parses, then sends **`LOCK(txn, rid, S/X)`** on **`lock_req`** → M1 replies **`GRANT`/`WAIT`/`ABORT`** on **`lock_grant`**.
4. On GRANT: M3 accesses pages via the buffer pool, spawns `query_exec` (rows come back via pipe), then replies **`done`/`failed` + rows** on **`result`** → M2.
5. On commit: M3 sends `UNLOCK` for all of the txn's locks (M1 wakes waiters).
6. On deadlock: M1 picks a victim → `ABORT` to M3 (undo + release) and the victim id on **`lock_abort`** → M2 **restarts** it.
7. Every module streams events to its GUI tab.

Integration requirements:
- A **launcher/supervisor** in `app/` starts `lockd`, `schedd`, `queryd` in a safe order (create/open FIFOs without hangs), and shows a status bar (up/down per module).
- **Ctrl+C (SIGINT) on the whole app** → the app forwards a clean shutdown to every module; **all modules stop, no zombies (`ps -ef | grep defunct` empty), all five FIFOs removed from `/tmp`** (graded test).
- Provide a **deterministic demo scenario** button group: "Run lock conflict", "Run deadlock", "Run RR demo", "Run FIFO vs LRU demo", so the instructor sees each behaviour in under a minute.

---

## 9. GUI (M7, one shared Qt main window)

`app/` contains the **shared Qt main window** (QMainWindow + QTabWidget with three tabs) and the `.pro`/CMake file. Each module's GUI panel lives in its own module folder as a `QWidget` subclass and is only *hosted* by `app/`. Rules:
- The GUI process **never blocks**: it receives module events through **pipes read by a `QSocketNotifier`** (or a thread-safe queue + `QTimer`), and sends commands through control pipes/FIFOs.
- Live updates (≥ 2 Hz), colour-coded, resizable layouts, a global menu (Start all / Stop all / Reset data), a shared log dock, and a **status bar** per module.
- A clean, consistent look; each tab matches the spec's panel list (Sections 5.8, 6.8, 7.8 above).
- Add the **Extra feature controls** (Section 10) on the Transactions tab.

---

## 10. EXTRA FEATURE (GROUP): "Crash-Safe Transactions (kill and recover)" — `extra-feature/`

Goal: killing a transaction at any moment must never leave dirty data or stuck locks, **except** that a transaction inside its commit section finishes the commit first.

Mechanisms (all required):
- **Process groups:** each `txn_worker` is placed in **its own process group** (`setpgid(0,0)` in the child **and** `setpgid(pid,pid)` in the parent, to avoid the race). A kill sends **`killpg(pgid, SIGTERM/SIGKILL)`** so any helper children die with it.
- **Signal sets:** during the **commit section**, `txn_worker` blocks `SIGTERM` using `sigemptyset/sigaddset/sigprocmask` (or `pthread_sigmask`); after commit completes it unblocks, and a pending SIGTERM is then delivered. Controlled by the GUI **"protect commit"** checkbox (when off, a kill during commit aborts immediately and the undo log rolls back).
- **GUI control:** per-transaction **Kill** button; checkbox **protect commit**; live view showing **which locks were released and which rows were rolled back**.

Member parts:
- **Member 1 (Lock Manager):** *lock cleanup* — on a dead txn, release all its locks and wake waiters (lock table), plus the **xv6 `dblock` exit path** (exit releases locks) as the kernel analogue. Add a `CLEANUP txn_id` control message (via `lock_req` action or a dedicated control) that M2/M3 send when a txn dies.
- **Member 2 (Scheduler):** process-group creation per `txn_worker`, `killpg`, signal masking of the commit section, Kill button. On death: mark aborted, notify M3/M1, restart per policy (or leave aborted if killed by user — user-killed txns are **not** auto-restarted; crash/`kill -9` outside GUI are restarted per the spec test).
- **Member 3 (Query Engine):** **undo log** — before-images of every modified row (txn id, table, key, old value) so uncommitted changes are rolled back on abort/kill; plus **`workload.sh`** (shell script) and the **experiment graph**.

Experiment: x = **number of killed transactions (0–10 of 30)**, y = **average recovery time (ms) until blocked transactions resume**. Compare **(a) this cleanup approach** vs **(b) a lock-timeout approach without cleanup** (blocked txns wait for e.g. a 2–5 s timeout before the lock is considered dead). `workload.sh` launches the app headless (CLI/test mode — design the modules so they can run without the GUI), runs 30 txns, kills k of them at random times, records recovery time, and writes `graphs/extra_recovery.csv` + `graphs/extra_recovery.png`.

Expect an **unseen test** at the demo (e.g. "kill this txn now", "kill during commit", "kill the one holding the hot row"), so every group member must be able to demonstrate and explain the whole flow.

---

## 11. XV6 DELIVERABLES (`xv6/`, `patches/`)

For **each** of the three syscalls (Sections 5.9, 6.9, 7.9), do everything an xv6 syscall needs:
`kernel/syscall.h` (number), `kernel/syscall.c` (table + extern), `kernel/sysproc.c` (or new `sysdb.c`) implementation, `kernel/proc.h`/`proc.c`/`trap.c` changes, `user/user.h` prototype, `user/usys.pl` stub, `Makefile` `UPROGS` entry, and the **test program** (`locktest.c`, `quantumtest.c`, `procstattest.c`).

Requirements:
- Builds and boots with `make qemu` (use `CPUS=2` or higher to prove SMP correctness); each test prints PASS/FAIL and runs from the xv6 shell.
- **Separate patches per member:** `patches/member1.patch`, `member2.patch`, `member3.patch` plus `patches/combined.patch` — generated with `git format-patch` / `git diff` from the **`xv6: original source`** start commit exactly as in Section 13. Verify with a script `scripts/verify_patches.sh` that applies `combined.patch` to a **clean xv6** checkout and builds it. Keep each member's xv6 diff **independent and non-conflicting** (separate files/regions where possible: Member 1 touches proc exit path + new lock table, Member 2 touches trap.c + proc quantum fields, Member 3 touches scheduler() + pstat). Struct `proc` additions from each member should be in clearly marked blocks.
- Comment every kernel change with `// G13-M<N>:` markers so the viva can find them instantly.

---

## 12. REQUIRED TEST CASES (automate as many as possible in `tests/`, plus a manual checklist)

| Owner | Test | Expected result |
|---|---|---|
| M1 | Two txns lock same row with X | Second waits; granted after first unlocks |
| M1 | Two txns lock rows in opposite order | Cycle found, one victim aborted, other commits |
| M2 | Scheduler runs 5 txns with RR, quantum 3 ticks | Each gets turns; SIGUSR1 preemption visible in the Gantt chart |
| M2 | `kill -9` a `txn_worker` while running | Zombie reaped; txn marked aborted and restarted |
| M3 | Run 20 queries with a 4-frame buffer pool | FIFO and LRU hit ratios differ and match the graph |
| M3 | Close `lock_req` FIFO while the engine runs | Engine reports error, no crash, no hang |
| Group | Run full app, press Ctrl+C | All modules stop, no zombies, all FIFOs removed |
| Group | Kill a txn holding X lock via GUI **during commit** | Commit finishes (signals blocked), then locks released |

Also add: unit tests for the lock compatibility matrix, WFG cycle detection (including 3-node cycles and no-cycle cases), SQL parser (valid/invalid), FIFO/LRU replacement (known textbook traces, e.g. reference string `7 0 1 2 0 3 0 4 2 3 0 3 2` with 3 frames), SJF/RR schedule order. Provide `make test` that runs everything and prints a summary. Use **Valgrind / ASan / TSan** runs and fix all reports (no data races on the lock table, ready queue, buffer pool).

---

## 13. REPOSITORY LAYOUT, GIT IDENTITY AND SUBMISSION (follow exactly)

Repository name: **`CS325L-A-G13-DatabaseLockManager`** (public on GitHub; one member creates, others added as collaborators).

```
CS325L-A-G13-DatabaseLockManager/
├── README.md                  build & run steps for the whole app (see 13.1)
├── CMakeLists.txt  (and Makefile wrapper)
├── .gitignore                 build/ *.o *.d *.img *.sym *.asm fs.img xv6.img *.pro.user moc_* ui_*
├── app/                       shared Qt main window + .pro / CMake file + launcher/supervisor
├── common/                    dblm_proto.h and tiny helpers (read_full/write_full/logging) — shared
├── module1-242763/            Member 1 ONLY (src/, include/, gui/, tests/, child lm_audit/)
├── module2-242838/            Member 2 ONLY (child txn_worker/)
├── module3-242748/            Member 3 ONLY (child query_exec/, data/)
├── extra-feature/             shared (workload.sh, docs, killpg/sigmask demo helpers)
├── xv6/                       shared xv6 source tree (first commit: "xv6: original source")
├── patches/                   member1.patch member2.patch member3.patch combined.patch
├── graphs/                    experiment CSVs and PNGs (m1_aborts, m2_waiting, m3_hitratio, extra_recovery)
├── scripts/                   run_experiments.sh, verify_patches.sh, check_clean_exit.sh (zombies+FIFOs)
├── tests/                     automated tests (group-level)
└── report/                    final report PDF (+ source)
```

### 13.1 README.md must contain
Prerequisites (packages: `build-essential cmake qt6-base-dev` or Qt5 equivalent, `qemu-system-misc`, riscv toolchain `gcc-riscv64-linux-gnu`, `python3-matplotlib`), exact build commands, how to start the app, how to boot xv6 with the combined patch (`make qemu`) and run the 3 tests, how to run the experiments and regenerate graphs, the list of FIFOs/signals, the demo script (minute-by-minute per the course's 15-minute slot), known limitations, and the team table.

### 13.2 Git rules (these are marked: 10 marks per student + evidence in the viva)
- Each member sets identity on every machine: `git config --global user.name "Hussain Mehdi (242763)"` / `"Muhammad Ehtisham (242838)"` / `"Nouman Akhtar (242748)"` and their GitHub-linked email.
- Commit **only your own module from your own account**; **small steps, a few commits per week, Week 9 → Week 14**; messages must be specific, e.g. `module1: add S/X compatibility check and wait queue`, `module3: add LRU replacement with pin counts`. No messages like "update"/"final".
- Shared dirs (`app/`, `common/`, `xv6/`, `extra-feature/`): any member may commit; own xv6 changes must also appear in the own patch file.
- **No force-push, no rebase/squash of pushed commits, no re-uploading the repo.**
- Patch generation (from repo root; `<start>` = hash of the `xv6: original source` commit):
  `git format-patch <start>..HEAD --author="Hussain" --stdout -- xv6/ > patches/member1.patch` (similar for the others with their author names)
  `git diff <start> HEAD -- xv6/ > patches/combined.patch`
  and verify `combined.patch` applies to a clean xv6 and boots.
- Final: tag `final-submission`, push the tag, `git rev-parse HEAD`, zip including `.git`: `zip -r G13-final.zip CS325L-A-G13-DatabaseLockManager -x "*/build/*"`.

**What the agent should do about Git:** do **not** run `git commit` / `git push` yourself unless I explicitly say which member's identity is configured on this machine. Instead, after each finished step, output a ready-to-copy block: the files changed, the owner member, and 1–3 suggested commit messages. Organize work so **each step touches a single member's folder** so ownership stays clean.

---

## 14. HOW YOU (THE AGENT) MUST WORK — PHASES AND VERIFICATION GATES

Work in the phases below. **Do not move to the next phase until the gate passes**, and show me the evidence (command output) at each gate. Ask me a question only if you are truly blocked; otherwise state your assumption and continue. At the start, reply with a **short plan and the list of assumptions**, then begin.

**Phase 0 — Scaffolding (Week 9).** Repo skeleton, CMake/Makefile, `.gitignore`, `common/dblm_proto.h` with message structs + helpers, logging, FIFO create/open/unlink helpers with unit tests, stub `lockd/schedd/queryd` that start, create/unlink their FIFOs and exit on SIGINT, empty Qt window with 3 tabs. *Gate:* `make all` succeeds with zero warnings; start/Ctrl+C leaves no FIFOs and no zombies.

**Phase 1 — Module cores in isolation (Weeks 9–10).** M1 lock table + compatibility + wait queues + upgrade (unit tests); M2 ready queue + SJF/RR + state machine with fake workers; M3 tokenizer/parser + tables + buffer pool FIFO/LRU (unit tests with the textbook trace). *Gate:* `make test` green; ASan/TSan clean.

**Phase 2 — OS mechanisms (Weeks 10–11).** All fork+exec children (`lm_audit`, `txn_worker`, `query_exec`) with `waitpid`/`SIGCHLD`; pipes; threads with required attributes (detached detector; 256 KB runner stacks; SCHED_RR with fallback); semaphores and mutexes; SIGALRM tick; SIGUSR1 preemption; SIGINT shutdown. *Gate:* module-level tests pass; `ps` shows no zombies after stress.

**Phase 3 — Integration (Week 11–12).** Wire the five FIFOs end-to-end per Section 8; deadlock detection + Wait-Die; victim restart; FIFO-closed error path. *Gate:* all rows of Section 12 pass except the extra feature ones.

**Phase 4 — GUI (Week 12).** Three panels + live pipes + controls + demo-scenario buttons. *Gate:* a manual walkthrough of the 4-minute integrated demo works with no freezes.

**Phase 5 — Extra feature (Week 12–13).** Process groups, sigprocmask, Kill button, protect-commit checkbox, undo log, lock cleanup, `workload.sh`. *Gate:* the two "kill" tests pass, including "kill during commit".

**Phase 6 — xv6 (Weeks 11–13, can run in parallel).** `dblock`, `setquantum`, `procstat` + kernel changes + 3 test programs; generate and verify patches. *Gate:* all three tests print PASS in QEMU with the combined patch on a clean tree.

**Phase 7 — Experiments & graphs (Week 13).** The four experiments with `scripts/run_experiments.sh`, CSVs and PNGs in `graphs/`. *Gate:* graphs generated from real runs, labelled axes, legends, repeated runs with mean/stddev.

**Phase 8 — Report, README, polish (Week 14).** Report PDF (see 15), README, cleanup, final patch verification, final tag instructions. *Gate:* fresh clone → follow README only → everything builds and runs on a clean Ubuntu VM.

### Engineering standards (apply everywhere)
- Every blocking call is interruptible or timed where sensible; no busy-waiting; no `sleep()`-based synchronization; no global mutable state without a mutex or `volatile sig_atomic_t`.
- Signal handlers: **async-signal-safe only** (`write`, `sem_post`, setting `sig_atomic_t` flags); no `printf`/`malloc`/mutex in handlers.
- Check all return values; handle `EINTR`, `EAGAIN`, short reads/writes, `SIGPIPE`.
- No memory leaks (Valgrind clean at shutdown), no data races (TSan clean), no zombies, no leftover FIFOs/temp files.
- Each source file starts with a header comment: module owner, purpose, which OS concepts it demonstrates. Put a `// VIVA:` comment next to each tricky line explaining *why* (e.g. why `setpgid` is called in both parent and child; why the SIGALRM handler only posts a semaphore). These comments are what the owner will use to explain the code.
- Keep functions short (< 60 lines), clear names, no dead code, consistent formatting (`clang-format` config included).
- Everything configurable (quantum, pool size, queue capacity, tick length, thread counts) via a single `config.h` + GUI controls, with sane defaults.
- Make it **robust under demo conditions**: starting in any order, stale FIFOs from a previous crash, repeated start/stop cycles 20× in a row, 50 concurrent transactions.

---

## 15. FINAL REPORT (`report/`) — generate source (LaTeX or Markdown → PDF) and PDF

Required by the course: **system design, one chapter per module, integration, extra feature, and each member's contribution.** Suggested outline:
1. Introduction, goals, team · 2. System design (architecture diagram, process/thread model table, IPC table, signal table, sync table) · 3. Module 1 chapter (design, data structures, algorithms, M6 experiment + graph + analysis, xv6 part with before/after code excerpts) · 4. Module 2 chapter · 5. Module 3 chapter · 6. Integration (message formats, sequence diagrams for: normal txn, lock wait, deadlock+restart, clean shutdown) · 7. Extra feature (design, signals/process groups, undo log, experiment vs lock-timeout baseline) · 8. Testing (the table in Section 12 with results, sanitizer results) · 9. Individual contributions (per member: modules/files/functions, commit counts, hardest bug) · 10. Limitations & future work · Appendix: how to run, patch application.

Use real numbers from `graphs/*.csv`; do not invent results. Include sequence diagrams (Mermaid/PlantUML rendered to PNG).

---

## 16. DEMO-DAY SUPPORT (also deliver as `DEMO_CHECKLIST.md`)

Per the course: 15-minute slot, no slides, starts already running.
- 0–2 min: app built on lab machine, xv6 booted with combined patch.
- 2–6 min: integrated run — all three tabs in one window, data flowing (one-click scenarios), then **Ctrl+C** shutdown (show `ps` + `ls /tmp/dblm_*` clean).
- 6–8 min: extra feature demo + instructor's **unseen test**.
- 8–14 min: each member alone for 3 min: runs own xv6 test, answers questions about own functions.
Provide a `scripts/demo_prep.sh` that checks out the tag, builds everything, builds xv6, and opens the graphs; and a one-page **viva cheat-sheet per module** (key functions, line locations, "how would you change X" answers such as switching victim policy, changing FIFO to LRU, changing quantum handling).

---

## 17. DEFINITION OF DONE (checklist you must tick off and show me at the end)

- [ ] All 7 features/areas (M1–M7) implemented for all three modules exactly as in Sections 5–7 (processes, IPC, signals, threads, sync, algorithms, experiment, GUI).
- [ ] All 5 FIFOs created/read/written/unlinked by the correct owner; stale-FIFO and closed-FIFO cases handled.
- [ ] `lm_audit`, `txn_worker`, `query_exec` created via `fork`+`exec`, reaped via `waitpid`; zero zombies under stress.
- [ ] Signals: SIGALRM tick, SIGUSR1 preemption, SIGCHLD reaping, SIGINT clean shutdown, SIGTERM blocking during commit.
- [ ] Threads: detached detector, 256 KB runner stacks, SCHED_RR pool with fallback, listener, dispatcher, statistics.
- [ ] Mutexes/semaphores exactly as listed in M5; TSan clean.
- [ ] Deadlock Detection and Wait-Die; SJF and RR; FIFO and LRU — all switchable at runtime from the GUI.
- [ ] Qt GUI with 3 tabs + extra-feature controls; live updates; demo scenarios.
- [ ] xv6: `dblock`, `setquantum`, `procstat` + kernel changes + `locktest.c`, `quantumtest.c`, `procstattest.c`, all PASS; patches verified on a clean tree.
- [ ] Extra feature "Crash-Safe Transactions" with experiment vs lock-timeout baseline.
- [ ] 4 experiment graphs from real data (CSV + PNG).
- [ ] All 8 test cases in Section 12 pass; `make test` green; sanitizers clean.
- [ ] Repo layout, README, `.gitignore`, patches, report PDF, demo checklist, viva cheat-sheets present.
- [ ] Per-step commit suggestions delivered so each member commits their own work, in small steps, from their own account.

---

## 18. FIRST ACTION

1. Read this entire brief.
2. Reply with: (a) a one-screen summary of your understanding, (b) your assumptions (Qt version, xv6-riscv, separate-process design), (c) the Phase 0 file list.
3. Immediately start Phase 0 and keep going phase by phase, stopping at each gate to show evidence. Begin now.
