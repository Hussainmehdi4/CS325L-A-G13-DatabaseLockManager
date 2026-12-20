# G13 Database Lock Manager

Operating Systems Lab (CS325L-A) — Group **G13**

## Team

| Member | Roll No | Module | Folder | xv6 Syscall |
|---|---|---|---|---|
| Hussain Mehdi | 242763 | Lock Manager & Deadlock Handling | `module1-242763/` | `dblock(int rid, int mode)` |
| Muhammad Ehtisham | 242838 | Transaction Scheduler (SJF / RR) | `module2-242838/` | `setquantum(int pid, int ticks)` |
| Nouman Akhtar | 242748 | Query Engine & Buffer Pool (FIFO / LRU) | `module3-242748/` | `procstat(int pid, struct pstat *st)` |

Shared components: `app/`, `common/`, `extra-feature/`, `xv6/`, `patches/`, `scripts/`, `graphs/`, `docs/`, `report/`.

## Prerequisites (Ubuntu / WSL2)

```sh
sudo apt update
sudo apt install -y build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-base-dev-tools python3 python3-matplotlib valgrind \
  qemu-system-misc qemu-system-riscv gcc-riscv64-linux-gnu
```

Optional (for compiling `report/report.md` to PDF):

```sh
sudo apt install -y pandoc texlive-latex-base texlive-latex-recommended
```

## Build & Run the Application

```sh
make all      # builds lockd, schedd, queryd, helpers, unit tests, and dblm_gui in ./build
make run      # launches the Qt6 GUI (./build/dblm_gui)
make test     # runs all 9 CTest checks (unit, protocol, stale FIFO, integration, recovery)
make clean    # removes ./build
```

Use a custom build directory (recommended when repo is on `/mnt/...`):

```sh
make all BUILD=$HOME/.cache/dblm-build
make test BUILD=$HOME/.cache/dblm-build
```

### Sanitizer & Valgrind Builds

```sh
cmake -S . -B build-asan  -DSANITIZE=address   && cmake --build build-asan  -j && ctest --test-dir build-asan  --output-on-failure
cmake -S . -B build-ubsan -DSANITIZE=undefined && cmake --build build-ubsan -j && ctest --test-dir build-ubsan --output-on-failure
cmake -S . -B build-tsan  -DSANITIZE=thread    && cmake --build build-tsan  -j && ctest --test-dir build-tsan  --output-on-failure
valgrind --leak-check=full ./build/lock_test
valgrind --leak-check=full ./build/scheduler_test
valgrind --leak-check=full ./build/query_test
```

## Run Experiments & Generate Graphs

```sh
bash scripts/run_experiments.sh
```

Produces reproducible CSVs (5 repetitions per point, fixed seeds) and PNG graphs in `graphs/`:
- `m1_aborts.{csv,png}` — aborted transactions: Deadlock Detection vs Wait-Die
- `m2_waiting.{csv,png}` — average waiting time (ms): SJF vs RR (`q=3`, `tick=10 ms`)
- `m3_hitratio.{csv,png}` — buffer pool hit ratio (%): FIFO vs LRU across 2–32 frames
- `m3_trace_check.csv` — 20-query, 4-frame reference trace check (matches GUI & `query_core_test`)
- `extra_recovery.{csv,png}` + `extra_recovery_raw.csv` + `extra_recovery_samples.csv` — crash-safe cleanup vs timeout baseline

## Build & Verify xv6 (Phase 6)

```sh
cd xv6
make -j$(nproc) fs.img kernel/kernel
make qemu CPUS=2
```

Inside the xv6 shell, run:

```sh
locktest
quantumtest
procstattest
```

Patch scripts:

```sh
bash scripts/make_patches.sh <xv6-original-commit-hash>
bash scripts/verify_patches.sh
```

## Named FIFOs & Signals

### Named FIFOs (in `/tmp/`)

| FIFO Path | Writer | Reader | Purpose |
|---|---|---|---|
| `/tmp/dblm_lock_req` | `queryd` | `lockd` | Lock acquire / unlock / cleanup requests |
| `/tmp/dblm_lock_grant` | `lockd` | `queryd` | Synchronous lock replies (`OK`, `WAIT`, `VICTIM`) |
| `/tmp/dblm_lock_abort` | `lockd` | `schedd` | Asynchronous deadlock / Wait-Die abort notifications |
| `/tmp/dblm_txn_ops` | `txn_worker`, `schedd` | `queryd` | SQL operations and `ROLLBACK` requests |
| `/tmp/dblm_result` | `queryd` | `schedd` | Operation results, `WAIT`, and `COMMITTED` acks |

### Signals

| Signal | Target | Purpose |
|---|---|---|
| `SIGINT`, `SIGTERM` | `dblm_gui`, daemons | Graceful shutdown, child reaping, FIFO unlink |
| `SIGALRM` | `lockd` | Periodic deadlock detector tick (1 s) |
| `SIGUSR1` | `txn_worker` | Preemption request at safe point (`raise(SIGSTOP)`) |
| `SIGCONT` | `txn_worker` | Resume preempted/stopped worker |
| `SIGUSR2` / `SIGURG` | `txn_worker` | Enable / disable `Protect commit` (`SIGTERM` masking) |
| `SIGWINCH` | `txn_worker` | Release experiment hold window |
| `SIGPIPE` | all daemons/GUI | Ignored so closed peers never crash a daemon |

## Known Limitations

- The database, undo log, and lock table are in-memory and do not survive a `queryd` crash or reboot.
- `schedd` keeps completed transaction records up to `SC_MAX_JOBS` (1024) per daemon lifetime.
- `extra-feature` protection guards against `SIGTERM` during commit; `SIGKILL` cannot be blocked.
- In `extra-feature/workload.py`, surviving `HOLD` owners remain in the RR queue; `grant_ms` isolates lock-grant latency from RR dispatch queueing (`running_ms`).
- xv6 QEMU tests require `qemu-system-riscv` (the package that provides `qemu-system-riscv64`; older Ubuntu builds also shipped it inside `qemu-system-misc`) and `gcc-riscv64-linux-gnu`.
