# G13 Database Lock Manager — Progress

## Environment Notes
- Repo path: `/mnt/e/My Data/5th-semester/OS/Lab/Project` (Windows mount `/mnt/e/`; `.git/` is **not** initialized here. An empty git skeleton exists at `/home/hussain/G13-Database-Lock-Manager`).
- No `git commit` or `git push` was run.
- Persistent build cache used: `/home/hussain/.cache/dblm-clean` (WSL2 clears `/tmp` across idle invocations).
- **Blocked (requires `sudo` password in WSL)**:
  1. `qemu-system-misc` (`qemu-system-riscv64`) + `gcc-riscv64-linux-gnu` -> xv6 QEMU build/boot + `verify_patches.sh` not yet executed.
  2. `python3-matplotlib` -> graphs were rendered with pure-Python PNG fallback in `scripts/plot_experiments.py` (all CSV data is real).
  3. `pandoc` + `texlive-latex-base` -> `report/report.md` written; PDF not yet compiled.

## Status Summary
- **Done**:
  - Step A: Full audit & baseline `make test` (9/9 PASS).
  - Step C (code & patches): Untouched `mit-pdos/xv6-riscv` (`fa2ddcb7ca87a77af579380a6eafd5aff163b44f`) cloned into `xv6/` (clean snapshot saved in `/home/hussain/.cache/xv6-clean`). Implemented `dblock` + `locktest.c` (`G13-M1`), `setquantum` + `quantumtest.c` (`G13-M2`), `procstat` + `pstat.h` + `procstattest.c` (`G13-M3`). Generated `patches/combined.patch` (812 lines), wrote `scripts/make_patches.sh` and `scripts/verify_patches.sh`.
  - Step B: Fixed `app/main.cpp` (formatted `rid` in shared log for `RELEASE`/`DEADLOCK`), fixed `module2-242838/gui/txn_panel.cpp` (scrollable Gantt, reserved bottom axis height), fixed `extra-feature/workload.py` (measures `M2 KILL → first waiter M1 GRANT` + records `running_ms` & per-kill samples). Wrote `scripts/experiments.c`, `scripts/plot_experiments.py`, `scripts/run_experiments.sh`. Generated real CSVs & PNGs for M1, M2, M3, M3 20-query check, and extra recovery + `graphs/README.md` + updated `extra-feature/README.md`.
  - Step D: Wrote `README.md`, updated `DEMO_CHECKLIST.md`, `.gitignore`, `scripts/demo_prep.sh`, `scripts/check_clean_exit.sh`, `docs/VIVA_M1.md`, `docs/VIVA_M2.md`, `docs/VIVA_M3.md`, `report/report.md`.
  - Step E: `scripts/verify_all.sh` — **ALL PASSED**: clean build + `make test` (9/9), Valgrind (4/4), ASan (7/7), UBSan (7/7), TSan (6/6), 20 start/stop cycles (20/20), GUI offscreen self-test (`PASS`), clean exit check (`PASS`).
- **Pending (after user runs `sudo apt install`)**:
  - Build & boot xv6 in QEMU, run `locktest`, `quantumtest`, `procstattest`, and `bash scripts/verify_patches.sh /home/hussain/.cache/xv6-clean`.
  - Re-render `graphs/*.png` with matplotlib.
  - Compile `report/report.md` → `report/report.pdf` (and render Mermaid diagrams to PNG if desired).

## Exact Next Commands for User
```sh
sudo apt update && sudo apt install -y qemu-system-misc gcc-riscv64-linux-gnu python3-matplotlib pandoc texlive-latex-base texlive-latex-recommended
cd "/mnt/e/My Data/5th-semester/OS/Lab/Project"
bash scripts/verify_patches.sh /home/hussain/.cache/xv6-clean
python3 scripts/plot_experiments.py --graphs graphs
pandoc report/report.md -o report/report.pdf
```
