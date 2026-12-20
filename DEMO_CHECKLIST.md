# G13 Demo Checklist (15-Minute Slot)

## Before the Slot

Run:

```sh
bash scripts/demo_prep.sh
```

Ensure both terminals are ready:
- Terminal 1: built Qt app (`./build/dblm_gui`) ready and open on screen
- Terminal 2: booted xv6 shell (`make qemu CPUS=2`) + `graphs/` open in viewer

## 15-Minute Schedule

| Time | Segment | Actions & Checks |
|---|---|---|
| **0–2 min** | Ready state | Show the running Qt GUI (all 3 status indicators green: `lockd`, `schedd`, `queryd`) and booted xv6 shell (`$ ls`). |
| **2–6 min** | Integrated run | Walk through all 3 tabs: (1) **Run lock conflict** & **Run deadlock** (show Wait-For graph, red victim, resource name in log, collapsed `xN` re-entrant grants); (2) **Run RR demo** (5 txns, `q=3`, preemption markers, scrollable Gantt without overlapping time label); (3) **Run FIFO vs LRU demo** (20-query 4-frame trace: FIFO 8/12, LRU 7/13, frame colour legend). Press **Ctrl+C** in launcher terminal and run `bash scripts/check_clean_exit.sh` (`ps -ef | grep defunct`, `ls /tmp/dblm_*`). |
| **6–8 min** | Extra feature + unseen test | Restart app. Run **Run kill recovery**: (a) kill holder of the hot row (`Kill selected`) while waiter blocks -> verify rollback & release; (b) toggle **Protect commit**, trigger kill during commit -> verify committed decision survives; (c) kill an unprotected txn during commit -> verify before-image rollback. Show `graphs/extra_recovery.png`. |
| **8–14 min** | Individual xv6 & viva (~2 min each) | Each member alone runs their xv6 test in QEMU and answers code questions using `docs/VIVA_<module>.md`:<br>• **M1 (242763)**: `locktest` (`dblock`, `S-S`, `X` wait, exit release)<br>• **M2 (242838)**: `quantumtest` (`setquantum`, `usertrap()` timer ticks)<br>• **M3 (242748)**: `procstattest` (`procstat`, `pstat.h`, `scheduler()` counters) |
| **14–15 min** | Wrap-up | Show `graphs/*.png` and `patches/combined.patch` verification summary. |

## Headless Checks

```sh
python3 tests/gui_smoke.py --bin build
bash scripts/check_clean_exit.sh
```
