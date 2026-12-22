# G13 Database Lock Manager — Progress

## Environment Notes
- Workspace: `/home/hussain/CS325L-A-G13-DatabaseLockManager`. No `git commit` or `git push` was run.
- `gcc-riscv64-linux-gnu` is installed (`riscv64-linux-gnu-gcc`). Package `qemu-system-misc` does **not** ship `qemu-system-riscv64` on this Ubuntu; that binary is in `qemu-system-riscv`, and `sudo` needs a password. T1 used a user-extracted binary of `qemu-system-riscv` 1:10.2.1+ds-1ubuntu3.4 at `/tmp/qemu-deb/extracted/usr/bin/qemu-system-riscv64` (QEMU 10.2.1).
- Clean xv6 tree: `~/.cache/xv6-clean` (no `.git` inside). Upstream recorded in `patches/XV6_BASE.txt` as `https://github.com/mit-pdos/xv6-riscv` commit `fa2ddcb7ca87a77af579380a6eafd5aff163b44f`.

## Status Summary
- **Done**:
  - Step A: Full audit & baseline `make test` (9/9 PASS).
  - Step C (code & patches): Untouched `mit-pdos/xv6-riscv` (`fa2ddcb7ca87a77af579380a6eafd5aff163b44f`) cloned into `xv6/` (clean snapshot saved in `/home/hussain/.cache/xv6-clean`). Implemented `dblock` + `locktest.c` (`G13-M1`), `setquantum` + `quantumtest.c` (`G13-M2`), `procstat` + `pstat.h` + `procstattest.c` (`G13-M3`). Generated `patches/combined.patch` (812 lines), wrote `scripts/make_patches.sh` and `scripts/verify_patches.sh`.
  - Step B: Fixed `app/main.cpp` (formatted `rid` in shared log for `RELEASE`/`DEADLOCK`), fixed `module2-242838/gui/txn_panel.cpp` (scrollable Gantt, reserved bottom axis height), fixed `extra-feature/workload.py` (measures `M2 KILL → first waiter M1 GRANT` + records `running_ms` & per-kill samples). Wrote `scripts/experiments.c`, `scripts/plot_experiments.py`, `scripts/run_experiments.sh`. Generated real CSVs & PNGs for M1, M2, M3, M3 20-query check, and extra recovery + `graphs/README.md` + updated `extra-feature/README.md`.
  - Step D: Wrote `README.md`, updated `DEMO_CHECKLIST.md`, `.gitignore`, `scripts/demo_prep.sh`, `scripts/check_clean_exit.sh`, `docs/VIVA_M1.md`, `docs/VIVA_M2.md`, `docs/VIVA_M3.md`, `report/report.md`.
  - Step E: `scripts/verify_all.sh` — **ALL PASSED**: clean build + `make test` (9/9), Valgrind (4/4), ASan (7/7), UBSan (7/7), TSan (6/6), 20 start/stop cycles (20/20), GUI offscreen self-test (`PASS`), clean exit check (`PASS`).
- **T1 done** (2026-12-22): `bash scripts/verify_patches.sh ~/.cache/xv6-clean` exit 0. Repo `xv6/` `make qemu CPUS=2` also ran. PASS lines: `PASS: locktest ALL PASSED`, `PASS: quantumtest ALL PASSED`, `PASS: procstattest ALL PASSED`. `RESULT locktest: PASS`, `RESULT quantumtest: PASS`, `RESULT procstattest: PASS` (both the patched clean tree and `xv6/`). `xv6/` has no `.o`, `.img`, `fs.img`, `kernel/kernel`, or nested `.git`.
- **T2 done**: `patches/member1.patch`, `patches/member2.patch`, `patches/member3.patch` from diff against `~/.cache/xv6-clean`, split on `G13-M1/M2/M3`. Applied in order to a clean tree: same tree as `patches/combined.patch` and as `xv6/`. `make fs.img kernel/kernel` in that tree exited 0. `patches/XV6_BASE.txt` written. `scripts/make_patches.sh` keeps git `format-patch` mode and falls back to the clean tree when there is no start commit.
- **Pending**: T3 matplotlib PNGs, T4 report PDF, T5 README build check, T6 file list.

## Exact Next Command
```sh
cd /home/hussain/CS325L-A-G13-DatabaseLockManager
python3 scripts/plot_experiments.py --graphs graphs
```
