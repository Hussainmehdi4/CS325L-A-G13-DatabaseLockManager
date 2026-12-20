# VIVA Cheat-Sheet — Module 1: Lock Manager (Hussain Mehdi, 242763)

## Key Functions (File & Purpose)

| Function | File | What it does |
|---|---|---|
| `lm_rid()` | `module1-242763/src/lock_table.c` | Packs `(table_id << 32) \| row_key` into a 64-bit resource ID (`LM_TABLE_KEY` = `UINT32_MAX` for table lock). |
| `lm_compatible()` | `module1-242763/src/lock_table.c` | S-S compatible; any combination with X conflicts. |
| `lm_wait_die()` | `module1-242763/src/lock_table.c` | Older requester waits (`req_age < holder_age`); younger dies (aborts). |
| `lm_request()` | `module1-242763/src/lock_table.c` | Handles re-entrant holds, S→X upgrade, conflict checks across row/table overlap, queuing, and Wait-Die. |
| `lm_cycle_victim()` | `module1-242763/src/lock_table.c` | Builds Wait-For graph (waiter→holder and waiter→earlier incompatible waiter), DFS cycle detection, picks youngest txn in cycle. |
| `lm_release_all()` | `module1-242763/src/lock_table.c` | Releases every lock held by a committing/aborted/killed txn and promotes eligible queued waiters. |
| `listen_requests()` | `module1-242763/src/lockd.c` | Thread reading `FIFO_LOCK_REQ` with `O_RDWR`, checks inode (`dblm_same_fifo`) to recover from stale FIFOs. |
| `detector()` | `module1-242763/src/lockd.c` | Thread woken by `SIGALRM` every 1 s via `sem_post(&ticks)`; serializes deadlock detection under `process_mu`/`table_mu`. |
| `kdblock()` / `dblock_release_all()` | `xv6/kernel/dblock.c` | Kernel lock table guarded by `dblock_lock` spinlock; `sleep_prepare`→`release`→`sleep` avoids lost wakeups; called from `kexit()`. |

## Synchronization & IPC
- `table_mu` protects `lm_table` state; FIFO writes and audit pipe writes happen **after** releasing `table_mu` so a slow peer never stalls the table.
- `sem_t requests` is a producer-consumer counting semaphore between `listen_requests` and the main loop.
- `sem_t ticks` decouples async-signal-safe `SIGALRM` handler from deadlock detection.
- `lm_audit` helper child receives lines over an anonymous `pipe()`, reaped with `waitpid()` on exit.

## "How would you change X?"

- **Switch victim policy (e.g., youngest → fewest locks held / oldest)**: Modify victim selection in `lm_cycle_victim()` (`module1-242763/src/lock_table.c`) — instead of comparing `age` (largest = youngest) across nodes on the DFS cycle, count each cycle member's held locks across `table->resources[]` and pick the minimum.
- **Add a new lock mode (e.g., Intention Shared `IS` / Intention Exclusive `IX`)**: Add enum values in `lm_mode` (`module1-242763/include/lock_table.h`), expand the compatibility matrix in `lm_compatible()`, and update upgrade/overlap logic in `lm_request()`.
- **Change `dblock` semantics (e.g., non-blocking try-lock mode `mode=3`)**: In `xv6/kernel/dblock.c` `kdblock()`, accept the new mode; when a conflict is found, release `dblock_lock` and immediately return `-1` (or `-2`) instead of entering the `sleep_prepare`/`sleep` loop.
- **Why `O_RDWR` on `FIFO_LOCK_REQ`?**: On Linux, opening a FIFO with `O_RDONLY` blocks until a writer opens it; `O_RDWR` lets `lockd` start independently and never hits EOF when all writers close.
- **Why `sleep_prepare()` before releasing `dblock_lock` in xv6?**: Prevents lost wakeups — if the holder calls `wakeup(&slot->chan)` right after `release(&dblock_lock)`, `wakeup()` clears `p->chan = 0`, causing `sleep()` to return immediately instead of sleeping forever.
