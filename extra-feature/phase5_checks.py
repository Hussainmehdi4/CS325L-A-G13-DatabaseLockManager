#!/usr/bin/env python3
"""Exercise real worker termination, commit protection and recovery."""
import argparse
import os
import signal
from pathlib import Path
import sys
import time
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tests"))
from phase3_driver import Events, Daemon, PATHS, stop_all, submit, committed


def event(events, module, kind, txn, after=0, timeout=20):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        for line in events.lines[after:]:
            fields=line.split()
            if len(fields)==5 and fields[:3]==[module,kind,str(txn)]:
                return fields
        time.sleep(.01)
    raise AssertionError(f"missing {module} {kind} {txn}; tail={events.lines[-20:]}")


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--bin", required=True)
    args=parser.parse_args()
    assert not any(os.path.lexists(p) for p in PATHS)
    events=Events()
    daemons=[]
    try:
        for name in ("lockd","queryd","schedd"):
            options=("--tick-ms","10","--quantum","3","--commit-ms","700") if name=="schedd" else ()
            daemons.append(Daemon(args.bin,name,events,*options))
        scheduler=daemons[2]
        hold="BEGIN; UPDATE accounts SET bal = bal + 7 WHERE id = 1; " + \
             "SELECT * FROM accounts WHERE id = 1; "*30+"COMMIT;"
        submit(scheduler,1,hold)
        scheduler.wait(lambda x:x=="PROGRESS 1 1")
        helper=event(events,"M2","HELPER",1)[3]
        submit(scheduler,2,"BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; COMMIT;")
        event(events,"M1","WAIT",2)
        scheduler.command("KILL 1")
        scheduler.wait(lambda x:x=="ABORT 1")
        committed(scheduler,2)
        event(events,"M3","ROLLBACK_ROW",1)
        event(events,"M1","RELEASE",1)
        assert not os.path.exists("/proc/"+helper), "helper survived"
        assert "RESTART 1" not in scheduler.lines
        submit(scheduler,3,"BEGIN; SELECT * FROM accounts WHERE id = 1; COMMIT;")
        committed(scheduler,3)
        scheduler.wait(lambda x:x.startswith("ROWS 3 1 1,11|"))
        print("PASS: user kill reaps group, rolls back row, releases X and resumes waiter")

        for txn,protected in ((4,True),(6,False)):
            before=len(events.lines)
            scheduler.command("PROTECT "+str(int(protected)))
            event(events,"M2","PROTECT",0,before)
            submit(scheduler,txn,"BEGIN; UPDATE accounts SET bal = bal + 5 WHERE id = 2; COMMIT;")
            event(events,"M2","COMMITTING",txn)
            scheduler.command(f"KILL {txn}")
            event(events,"M2","KILL",txn)
            if protected:
                committed(scheduler,txn)
                event(events,"M3","COMMIT",txn)
                print("PASS: protected commit finishes before locks are released")
            else:
                scheduler.wait(lambda x:x==f"ABORT {txn}")
                event(events,"M3","ROLLBACK_ROW",txn)
                assert f"RESTART {txn}" not in scheduler.lines
                print("PASS: unprotected commit is killed and rolled back")
        submit(scheduler,8,"BEGIN; SELECT * FROM accounts WHERE id = 2; COMMIT;")
        committed(scheduler,8)
        scheduler.wait(lambda x:x.startswith("ROWS 8 1 2,25|"))

        submit(scheduler,9,hold)
        start=scheduler.wait(lambda x:x.startswith("START 9 "))
        scheduler.wait(lambda x:x=="PROGRESS 9 1")
        helper=event(events,"M2","HELPER",9)[3]
        os.kill(int(start.split()[2]),signal.SIGKILL)
        scheduler.wait(lambda x:x=="RESTART 9")
        committed(scheduler,9,60)
        assert not os.path.exists("/proc/"+helper), "orphan helper"
        print("PASS: external SIGKILL reaps helpers and restarts the transaction")
    finally:
        stop_all(daemons)
        events.close()
    assert not any(os.path.lexists(p) for p in PATHS)
    import subprocess
    states=subprocess.run(["ps","-eo","stat=,comm="],capture_output=True,text=True).stdout
    assert not any(x.split()[0].startswith("Z") and x.split()[1] in
        ("lockd","schedd","queryd","txn_worker","query_exec","lm_audit")
        for x in states.splitlines() if len(x.split())>=2)
    print("PASS: SIGINT shutdown leaves no project zombies or FIFOs")


if __name__=="__main__":
    main()
