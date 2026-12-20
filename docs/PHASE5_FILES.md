# Phase 5 files by member

## M1

- `module1-242763/src/lockd.c` — cleanup events and resource names for deadlocks.
- `module1-242763/gui/lock_panel.h` and `lock_panel.cpp` — grouped re-entry logs.

## M2

- `module2-242838/src/schedd.c` — process groups, user kills and recovery controls.
- `module2-242838/src/txn_worker.c` — signal masking and helper lifetime.
- `module2-242838/gui/txn_panel.h` and `txn_panel.cpp` — kill, protection and recovery events.

## M3

- `module3-242748/src/queryd.c` — rollback and commit decisions.
- `module3-242748/include/query_trace.h` — shared M3 reference trace.
- `module3-242748/tests/query_core_test.c` — trace uses the same references.
- `module3-242748/gui/query_panel.h` and `query_panel.cpp` — reset, trace and legend.

## Shared

- `app/main.cpp` — kill walkthrough and recovery event routing.
- `common/dblm_proto.h`, `common/EVENT_STREAM.md` — protocol and event documentation.
- `CMakeLists.txt` — recovery test registration.
- `extra-feature/README.md`, `phase5_checks.py`, `workload.sh`, `workload.py`, `plot.py`.
- `graphs/extra_recovery.csv`, `extra_recovery_raw.csv`, `extra_recovery.png`.
- `docs/screenshots/kill-recovery.png`, `PHASE5_FILES.md`, `PHASE5_TEST_RESULTS.md`.

## Suggested commit messages

- M1 — `Report lock cleanup and group reentrant grants`
- M2 — `Add process-group kills and protected commit handling`
- M3 — `Restore killed transactions and share the query trace`
- Shared — `Add recovery workload, graph and integration checks`
