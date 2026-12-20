# G13 Experiment Graphs & Interpretation

All CSVs and PNGs are produced headlessly by `bash scripts/run_experiments.sh` using fixed seeds and **5 repetitions per point** (error bars show ±1 sample standard deviation).

PNGs are rendered by `python3 scripts/plot_experiments.py --graphs graphs` (matplotlib when it is installed).

## 1. M1 — Aborted Transactions (`m1_aborts.csv`, `m1_aborts.png`)
- **Setup**: 5 to 50 concurrent transactions locking 2–4 distinct rows (75% X, 25% S) from a hot set of 6 rows in random order, using `module1-242763`'s `lm_table` core.
- **Actual results**:
  - At `n=5`: Deadlock Detection `2.20 ± 2.05` aborts vs Wait-Die `11.40 ± 6.91`.
  - At `n=25`: Deadlock Detection `145.60 ± 29.43` vs Wait-Die `777.60 ± 217.47`.
  - At `n=50`: Deadlock Detection `675.80 ± 128.41` vs Wait-Die `4114.80 ± 883.86`.
- **Interpretation**: Both policies grow super-linearly with contention on a 6-row hot set, but Wait-Die triggers roughly **5–6× more aborts** than Deadlock Detection because Wait-Die preemptively aborts *any* younger requester that conflicts with an older holder — even when no cycle exists. Deadlock Detection waits and aborts only the youngest member of a confirmed wait-for cycle, preserving older work.

## 2. M2 — Average Waiting Time (`m2_waiting.csv`, `m2_waiting.png`)
- **Setup**: 10 to 100 transactions with random bursts (1–15 ticks), `quantum = 3`, `tick_ms = 10 ms`, capacity `64`, using `module2-242838`'s `sc_scheduler` core. Identical workloads and seeds for both policies.
- **Actual results**:
  - At `n=10`: SJF `239.60 ± 66.89 ms` vs RR `453.20 ± 123.45 ms`.
  - At `n=50`: SJF `1151.00 ± 127.22 ms` vs RR `2232.64 ± 228.11 ms`.
  - At `n=100`: SJF `2429.34 ± 212.83 ms` vs RR `3886.16 ± 213.65 ms`.
- **Interpretation**: SJF consistently achieves **37–49% lower average waiting time** than RR because it prioritizes short jobs first (minimizing mean wait time by the classic scheduling optimality property). RR trades higher average wait time for fairness and bounded response time under preemption. Above `n=64`, admission throttling keeps the ready queue within `SC_MAX_READY`, flattening RR's slope slightly from `n=80` to `n=100`.

## 3. M3 — Buffer Pool Hit Ratio (`m3_hitratio.csv`, `m3_hitratio.png`, `m3_trace_check.csv`)
- **Setup**: 500 page accesses per trial (70% locality over a 5-page hot set + 30% looping scan over 12 pages) across 2, 4, 8, 16, and 32 frames, using `module3-242748`'s `qe_pool` core.
- **Actual results**:
  - 2 frames: FIFO `27.12 ± 3.10%` vs LRU `27.40 ± 3.77%`
  - 4 frames: FIFO `49.48 ± 2.05%` vs LRU `51.52 ± 2.17%`
  - 8 frames: FIFO `67.00 ± 1.40%` vs LRU `74.44 ± 1.39%`
  - 16 & 32 frames: both `97.60 ± 0.00%` (488 hits, 12 cold misses)
- **Interpretation**: Once the pool exceeds the 5-page hot set (8 frames), **LRU outperforms FIFO by 7.44 percentage points** because LRU retains frequently revisited hot pages instead of evicting them due to age. At 16 and 32 frames, the entire 12-page working set fits in memory so both policies suffer only the 12 compulsory cold misses.
- **Reference 20-query, 4-frame check (`m3_trace_check.csv`)**: on this trace FIFO got **8 hits** and LRU got **7 hits**. At 16 and 32 frames the two policies are equal (both `97.60%`, 12 cold misses). The 20-query numbers match `query_core_test.c` and the GUI **Run trace** button.

## 4. Extra Feature — Lock Recovery Time (`extra_recovery.csv`, `extra_recovery_raw.csv`, `extra_recovery_samples.csv`, `extra_recovery.png`)
- **Setup**: Real `lockd`, `queryd`, and `schedd` daemons (`--tick-ms 10 --quantum 3 --commit-ms 0`), 30 transactions (10 lock owners + 20 waiting writers, 2 per owner), `k ∈ {0,2,4,6,8,10}` killed owners, `timeout_ms = 2000 ms`, 5 reps per point.
- **Definition**: Recovery time (`grant_ms`) is elapsed time from `M2 KILL` of a lock owner (confirmed to have at least one waiter) until the **first** blocked waiter receives `M1 GRANT`.
- **Actual results (`grant_ms`)**:
  - Cleanup (`k=2..10`): **`0.82–1.10 ms`** (stddev `0.09–0.41 ms`) — immediate rollback and lock release across all `k`.
  - Timeout (`k=2..10`): **`2000.90–2001.12 ms`** (stddev `0.05–0.43 ms`) — flat at the configured `2000 ms` timeout. The cleanup-versus-timeout gap is by design: the baseline is simply that 2 s timeout, not a second recovery algorithm.
- **Also recorded (`running_ms`)**: Elapsed time until that first waiter is next dispatched (`M2 RUNNING`) falls linearly from `448.17 ms` (`k=2`) to `128.62 ms` (`k=10`) for cleanup and `2446.49 ms` to `2028.75 ms` for timeout, because surviving `HOLD` owners remain in `schedd`'s single-CPU RR queue. Recording both metrics confirms that lock-recovery itself is independent of `k` and roughly **1800–2400× faster** with immediate cleanup than a 2-second timeout.
