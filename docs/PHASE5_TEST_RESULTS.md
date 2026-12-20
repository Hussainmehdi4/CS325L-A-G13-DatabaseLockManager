# Phase 5 verification

## Recovery tests

```text
PASS: user kill reaps group, rolls back row, releases X and resumes waiter
PASS: protected commit finishes before locks are released
PASS: unprotected commit is killed and rolled back
PASS: external SIGKILL reaps helpers and restarts the transaction
PASS: SIGINT shutdown leaves no project zombies or FIFOs
```

## Regression

```text
Normal:    100% tests passed, 0 tests failed out of 9
ASan:      100% tests passed, 0 tests failed out of 9
UBSan:     100% tests passed, 0 tests failed out of 9
TSan:      100% tests passed, 0 tests failed out of 9
GUI READY
GUI SELFTEST PASS
PASS: offscreen GUI startup, scenarios, SIGINT shutdown, no zombies or FIFOs
PASS: 200 scripted transactions committed
PASS: 20 start/stop cycles, all startup orders and stale FIFOs
PASS: SIGINT removed all five FIFOs
PASS: no project zombies
Valgrind logs checked: 292
Regression status: 0
```

The sanitizer suites ran the nine CTest checks and additional headless
integration checks. The GUI smoke test ran on the normal build. Valgrind
covered the core tests, daemon integration and Phase 5 recovery checks.
The 20-query M3 test reports FIFO 8 hits and 12 misses, LRU 7 hits and
13 misses. The GUI uses the same reference trace.

## Experiment

All six kill counts were tested five times per approach, with 30
transactions per trial and a 2000 ms timeout. The summary, sample standard
deviations and raw trial averages are in `graphs/extra_recovery.csv` and
`graphs/extra_recovery_raw.csv`. The plot is `graphs/extra_recovery.png`.
The zero-kill point is defined as zero because no killed-owner waiters resume.
See `extra-feature/README.md` for the measurement method and limitations.

The Kill-flow screenshot is `docs/screenshots/kill-recovery.png`.
No Git commits were made.
