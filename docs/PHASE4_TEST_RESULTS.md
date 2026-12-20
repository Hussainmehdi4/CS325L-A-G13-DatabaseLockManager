# Phase 4 verification

## RR and contention preflight

```text
PASS: 5 RR transactions committed, quantum=3
PASS: 50 contending transactions committed; balance=60
PASS: 25 SIGUSR1 safe-point preemptions; sample events
M2 PREEMPT 1 0 0
M2 PREEMPT 1 0 0
M2 PREEMPT 2 0 0
M2 PREEMPT 3 0 0
M2 PREEMPT 4 0 0
PASS: 49 lock waits observed
PASS: no hangs, project zombies or leftover FIFOs
```

## GUI and regression

```text
GUI READY
GUI SELFTEST PASS
PASS: offscreen GUI startup, scenarios, SIGINT shutdown, no zombies or FIFOs
100% tests passed, 0 tests failed out of 8
PASS: 200 scripted transactions committed
PASS: 20 start/stop cycles, all startup orders and stale FIFOs
PASS: SIGINT removed all five FIFOs
PASS: no project zombies
```

The normal suite also covered lock conflicts, deadlock rollback and restart,
Wait-Die, worker termination, closed lock requests, and event delivery.
ASan, UBSan and TSan each passed all eight CTest tests and the additional
integration run with five stress transactions and two restart cycles.
Valgrind passed the unit and daemon integration checks across 257 logs,
including 20 restart cycles. The offscreen GUI smoke test used the normal build.

Run the normal tests with `make test`. Run the GUI smoke test with
`python3 tests/gui_smoke.py --bin build`. Run the full headless integration
test with `python3 tests/phase3_driver.py --bin build --stress 200 --cycles 20`.
Event records are best effort, so individual counts can vary between runs.

## Suggested commit messages

- M1: `Add lock table panel and wait-for graph snapshots`
- M2: `Add transaction dashboard, Gantt chart and scheduler controls`
- M3: `Add query console and live buffer-pool visualization`
- Shared: `Add Qt supervisor, scenario controls and offscreen verification`

No Git commits were made.
