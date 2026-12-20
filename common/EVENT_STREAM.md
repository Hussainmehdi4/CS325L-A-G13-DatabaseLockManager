# Headless controls and event stream

Each daemon accepts newline-delimited commands on standard input.

| Daemon | Commands |
|---|---|
| lockd | `MODE detect`, `MODE waitdie`, `DUMP`, `STOP` |
| schedd | `ADD 42 BEGIN; UPDATE accounts SET bal = bal - 50 WHERE id = 1; COMMIT;`, `MODE rr`, `MODE sjf`, `QUANTUM 3`, `STOP` |
| queryd | `MODE fifo`, `MODE lru`, `SIZE 4` |

Use `--tick-ms 100 --quantum 3 --policy rr` when starting schedd to configure scheduling.
Scripts must end each statement with a semicolon. A statement is limited to 383 bytes and a script to 2047 bytes. Point predicates on ID use row locks. Scans use table locks.

For GUI events, create a pipe and pass its **nonblocking write descriptor** to each daemon in the `DBLM_EVENT_FD` environment variable. Keep the read end open while daemons run. Each record is one ASCII line with five space-separated fields.

```
MODULE EVENT TXN_ID A B
```

Records are written atomically and are best effort. A full pipe may drop events so the GUI must tolerate gaps. Standard output remains available for headless command responses and diagnostics go to standard error and logs.

| Module | Events | A | B |
|---|---|---|---|
| M1 | GRANT, WAIT | resource ID | lock mode, 1 S or 2 X |
| M1 | RELEASE | resource ID | action |
| M1 | DEADLOCK | victim's waiting resource ID | 0 |
| M1 | REENTER | resource ID | requested lock mode |
| M1 | CLEANUP | released lock count | generation |
| M1 | ABORT | attempt | 0 |
| M1 | SNAP_BEGIN, SNAP_END | 0 | 0 |
| M1 | HELD, QUEUED | resource ID | lock mode |
| M1 | EDGE | blocking transaction ID | resource ID |
| M2 | READY | statement count | original start time in monotonic milliseconds |
| M2 | RUNNING | attempt | monotonic milliseconds |
| M2 | PROGRESS | statement index | attempt |
| M2 | BLOCKED | statement index | 0 |
| M2 | PREEMPT, COMMIT, ABORT | attempt | 0, average wait in ms for COMMIT, or cleanup success for ABORT |
| M2 | RESTART | retry count | original start time |
| M2 | KILL, COMMITTING | attempt | 0 |
| M2 | HELPER | helper PID | 0 |
| M2 | PROTECT | 0 or 1 | 0 |
| M3 | BEGIN | attempt | original start time |
| M3 | COMMIT, ROLLBACK | attempt | held resource count |
| M3 | ROLLBACK_ROW | table ID | row ID |
| M3 | HIT, MISS | page ID | unsigned maximum |
| M3 | EVICT | incoming page ID | evicted page ID |
| M3 | FRAME | frame index | page ID in high 32 bits, pins shifted left one, dirty in bit 0 |
| M3 | POOL, POOL_RESET | frame count | replacement policy, 0 FIFO or 1 LRU |
| M3 | COUNTS | total hits | total misses |

The GUI requests a lock snapshot every 500 ms. A deadlock also triggers a
snapshot before the victim is removed. Snapshot records use the transaction
field for the holder or waiter. Edges point from waiter to blocker.
The GUI tolerates dropped records and refreshes on the next snapshot.

Scheduler controls also accept `KILL id`, `PROTECT 0` or `PROTECT 1`,
`RECOVERY cleanup`, `RECOVERY timeout 2000` through `5000`, and
`HOLD milliseconds` for the next submitted transaction and
`RELEASE_HOLD id` to end the delay early. HOLD simulates a long operation
for the recovery experiment. M1 emits a RELEASE for every
held resource during CLEANUP. See `extra-feature/README.md` for the
commit and recovery boundaries.

Table IDs are 1 accounts, 2 employees and 3 inventory. Resource IDs contain the table ID in the upper 32 bits and the row ID in the lower 32 bits. The lower value `4294967295` denotes a table lock.

FIFO messages use the packed `dblm_message` in `dblm_proto.h`. The timestamp remains unchanged on retries. The generation increases on each retry and separates late replies from the current attempt. The action on an operation is its statement index. Scheduler cleanup uses the maximum unsigned action.
