#!/usr/bin/env python3
"""Preflight checks for the Qt phase using the headless event stream."""
import argparse
import os
import subprocess
from phase3_driver import Events, PATHS, start, stop_all, submit, committed


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", required=True)
    args = parser.parse_args()
    if any(os.path.lexists(path) for path in PATHS):
        raise SystemExit("DBLM FIFOs already exist")
    events = Events()
    daemons, d = start(args.bin, events, tick="10")
    try:
        scheduler = d["schedd"]
        script = "BEGIN; " + "SELECT * FROM accounts WHERE id = 1; " * 10 + "COMMIT;"
        submit(scheduler, 1, script)
        scheduler.wait(lambda line: line == "PREEMPT 1", 30)
        for txn in range(2, 6):
            submit(scheduler, txn, script)
        for txn in range(1, 6):
            committed(scheduler, txn, 90)
        print("PASS: 5 RR transactions committed, quantum=3")
        hold = "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; " + \
               "SELECT * FROM accounts WHERE id = 1; " * 10 + "COMMIT;"
        submit(scheduler, 100, hold)
        scheduler.wait(lambda line: line == "PROGRESS 100 1")
        for txn in range(101, 150):
            submit(scheduler, txn, "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; COMMIT;")
        for txn in range(100, 150):
            committed(scheduler, txn, 120)
        submit(scheduler, 200, "BEGIN; SELECT * FROM accounts WHERE id = 1; COMMIT;")
        committed(scheduler, 200)
        scheduler.wait(lambda line: line.startswith("ROWS 200 1 1,60|"))
        print("PASS: 50 contending transactions committed; balance=60")
    finally:
        stop_all(daemons)
        events.close()
    preempts = [line for line in events.lines if line.startswith("M2 PREEMPT ")]
    waits = [line for line in events.lines if line.startswith("M1 WAIT ")]
    assert preempts and waits
    print(f"PASS: {len(preempts)} SIGUSR1 safe-point preemptions; sample events")
    for line in preempts[:5]:
        print(line)
    print(f"PASS: {len(waits)} lock waits observed")
    assert not any(os.path.lexists(path) for path in PATHS)
    states = subprocess.run(["ps", "-eo", "stat=,comm="], capture_output=True, text=True).stdout
    assert not any(x.split()[0].startswith("Z") and x.split()[1] in
                   ("lockd", "schedd", "queryd", "lm_audit", "txn_worker", "query_exec")
                   for x in states.splitlines() if len(x.split()) >= 2)
    print("PASS: no hangs, project zombies or leftover FIFOs")


if __name__ == "__main__":
    main()
