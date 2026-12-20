# Crash-Safe Transactions

The Transactions tab's **Kill selected** sends a user kill to the scheduler.
**Protect commit** applies to current and future workers. A protected worker
blocks SIGTERM during its commit window, then restores its signal mask after
the commit acknowledgement. A pending SIGTERM can then be delivered. An
unprotected worker can terminate during the window and the query daemon
restores its before-images. Once the query daemon has accepted COMMIT, that
decision wins even if the worker dies before receiving its acknowledgement.
SIGKILL cannot be blocked.

The scheduler creates each worker's process group in both parent and child.
It signals the group and adopts and reaps surviving helper descendants.
User kills do not restart. Unexpected worker exits, including external
SIGKILL, roll back and retry with the original timestamp and bounded backoff.
The query daemon restores rows before sending CLEANUP to the lock daemon.
The shared log shows rollback rows and released resources.

This feature protects transactions against worker failure while the daemons
remain alive. The database and undo log are in memory and do not survive a
query daemon or machine crash.

## Run the experiment

Build with `make all`, then run

```sh
bash extra-feature/workload.sh --bin build --repeats 5 --timeout-ms 2000
python3 extra-feature/plot.py --csv graphs/extra_recovery.csv --out graphs/extra_recovery.png
```

Timeouts may be 2000–5000 ms. Each trial runs 30 transactions, with ten
distinct lock owners and twenty waiting writers. The workload chooses
random owners and kill times using repeatable seeds. The same seeds are
used for both approaches. Cleanup releases locks after rollback. The timeout
comparison retains the dead owner's locks until the configured timeout,
then rolls back and releases them.

## Recovery time definition

**Recovery time** is defined as the elapsed wall-clock time from the observed `M2 KILL` event of a killed lock-holding transaction until the **first** transaction that was blocked on that killed transaction's lock resumes (receives `M1 GRANT`).

- Only kills of transactions that hold a lock with **at least one confirmed waiter** (`M1 WAIT`) are counted; if a kill ever has no waiter, the trial is flagged/redone.
- Per-kill samples are written to `graphs/extra_recovery_samples.csv` (one row per killed owner with `victim`, `waiters_on_lock`, `first_waiter`, `grant_ms`, and `running_ms`).
- `graphs/extra_recovery_raw.csv` stores per-trial averages across the `k` killed owners, and `graphs/extra_recovery.csv` stores the mean and sample standard deviation over the 5 repetitions.
- Both `grant_ms` (lock-grant resumption, primary plotted metric) and `running_ms` (when `schedd` next dispatches that waiter as `M2 RUNNING`) are recorded.

### Why the earlier plot drifted downward as `k` increased

The earlier script measured `M2 KILL → M2 RUNNING` instead of `M2 KILL → M1 GRANT`. Because the 10 lock owners slept inside `HOLD 30000` without calling `sc_block()`, every surviving (unkilled) owner remained in `schedd`'s single-CPU round-robin ready queue. With `quantum = 3` and `tick_ms = 10 ms`, each surviving owner added roughly 50–55 ms of RR queueing delay before a newly unblocked waiter was dispatched. Killing more owners removed those RR contenders, making `running_ms` fall linearly from ~714 ms (`k=2`) to ~247 ms (`k=10`) for cleanup and from ~2721 ms to ~2092 ms for timeout (notice the difference between the two curves stayed nearly constant at ~2000 ms, the configured timeout). Measuring `M1 GRANT` isolates lock-recovery latency itself: cleanup stays near a few tens of milliseconds and timeout sits flat near `timeout_ms` (2000 ms).

The zero-kill point (`k = 0`) is defined as `0.0 ms` because no waiter resumes due to a kill. Error bars show one sample standard deviation across 5 repetitions. The experiment requires exclusive use of `/tmp/dblm_*` FIFO paths while running.

## Verify

```sh
python3 extra-feature/phase5_checks.py --bin build
python3 tests/gui_smoke.py --bin build --snapshots docs/screenshots
make test
```

The GUI walkthrough includes **Run kill recovery**. Select the first
transaction and press **Kill selected** while the second waits.
