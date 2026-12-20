# VIVA Cheat-Sheet — Module 3: Query Engine & Buffer Pool (Nouman Akhtar, 242748)

## Key Functions (File & Purpose)

| Function | File | What it does |
|---|---|---|
| `qe_parse()` | `module3-242748/src/parser.c` | Recursive-descent SQL parser for `SELECT`, `INSERT`, `UPDATE` (including `col = col +/- k`), `DELETE` with error reporting. |
| `qe_pool_init()` | `module3-242748/src/buffer_pool.c` | Initializes `1..32` frames, policy (`QE_FIFO` / `QE_LRU`), logical clock, hit/miss counters. |
| `qe_pin()` | `module3-242748/src/buffer_pool.c` | Looks up page (hit updates `touched = ++clock`), or selects unpinned victim (lowest `loaded` for FIFO, lowest `touched` for LRU), flushes dirty victim, loads from simulated disk. |
| `qe_unpin()` / `qe_flush()` | `module3-242748/src/buffer_pool.c` | Decrements pin count, marks dirty bit, writes dirty frames back to disk on eviction or flush. |
| `qe_execute()` | `module3-242748/src/database.c` | Executes plans against pinned pages across `accounts`, `employees`, `inventory` (8 pages/table, 4 rows/page). |
| `qe_read_row()` / `qe_restore_row()` | `module3-242748/src/database.c` | Captures before-images into undo log on `UPDATE`/`DELETE`/`INSERT` and restores rows on `ROLLBACK` (before `CLEANUP`). |
| `queryd.c` | `module3-242748/src/queryd.c` | Reads `FIFO_TXN_OPS`, acquires locks synchronously over `FIFO_LOCK_REQ`/`FIFO_LOCK_GRANT`, restores undo log before `CLEANUP`, replies on `FIFO_RESULT`. |
| `sys_procstat()` | `xv6/kernel/sysproc.c` + `kernel/pstat.h` | Scans `proc[]` under `p->lock`, copies snapshot into local `struct pstat`, releases `p->lock`, then calls `copyout()` safely. |

## Reference 20-Query Trace (`module3-242748/include/query_trace.h`)
- Page sequence: `{0,1,2,0,3,0,4,0,1,2,3,0,4,1,0,2,3,0,1,4}` with **4 frames**.
- Exact verified counts (same in `query_core_test`, `m3_trace_check.csv`, and GUI **Run trace**):
  - **FIFO**: `8 hits, 12 misses` (40.0%)
  - **LRU**: `7 hits, 13 misses` (35.0%)
  - *(Note: on this specific sequence FIFO slightly beats LRU due to the looping re-reference pattern; on locality+scan workloads with larger pools, LRU typically matches or beats FIFO.)*

## "How would you change X?"

- **Change FIFO to LRU (or Clock / Second-Chance)**: In `qe_pin()` (`module3-242748/src/buffer_pool.c`), victim selection picks the unpinned frame with smallest `loaded` (FIFO) vs smallest `touched` (LRU). To add Clock, add a `ref_bit` to `qe_frame` and a `hand` index to `qe_pool`, advancing `hand` until finding an unpinned frame with `ref_bit == 0` (clearing 1s as it sweeps).
- **Add a field to `struct pstat` (e.g., `parent_pid`)**: Add the field to `xv6/kernel/pstat.h`, populate it under `p->lock` (or `wait_lock` for `p->parent`) in `sys_procstat()`, and print it in `xv6/user/procstattest.c`.
- **Change `procstat` to avoid holding `p->lock` during `copyout()`**: We already do this — we copy into a stack `struct pstat st`, release `p->lock`, and *then* call `copyout()`, because `copyout()` can traverse page tables and must not be called while holding another process's spinlock.
- **Why pin protection matters**: If all frames have `pins > 0`, `qe_pin()` returns `NULL` instead of evicting an in-use frame, preventing silent corruption of active SQL operations.
- **Why restore before-images before sending `CLEANUP`?**: If `queryd` released locks before undoing writes, a waiting transaction could acquire the lock and read uncommitted dirty data from the killed transaction.
