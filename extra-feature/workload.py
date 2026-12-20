#!/usr/bin/env python3
"""Measure lock-waiter resumption after kills using the real daemons."""
import argparse
import csv
import os
from pathlib import Path
import random
import statistics
import sys
import time

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tests"))
from phase3_driver import Events, Daemon, PATHS, stop_all, submit


class TimedEvents(Events):
    def collect(self):
        with os.fdopen(self.read) as stream:
            for line in stream:
                self.lines.append((time.monotonic_ns(),line.strip()))

    def wait(self, prefix, after, timeout=60, not_before=0):
        end=time.monotonic()+timeout
        while time.monotonic()<end:
            for stamp,line in self.lines[after:]:
                if stamp>=not_before and line.startswith(prefix+" "):
                    return stamp,line.split()
            time.sleep(.005)
        raise AssertionError(f"missing {prefix}: {self.lines[-15:]}")


def resource(i):
    return ("accounts","bal",i+1) if i<8 else ("employees","salary",i-7)


def trial(scheduler,events,base,k,timeout_ms,approach,seed):
    start=len(events.lines)
    scheduler.command("RECOVERY cleanup" if approach=="cleanup" else f"RECOVERY timeout {timeout_ms}")
    # Ten owners retain distinct X locks. Two writers wait on each owner.
    for i in range(10):
        table,col,row=resource(i)
        scheduler.command("HOLD 30000")
        submit(scheduler,base+i,f"BEGIN; UPDATE {table} SET {col} = {col} + 1 WHERE id = {row}; COMMIT;")
    for i in range(10):
        scheduler.wait(lambda line,i=i:line==f"PROGRESS {base+i} 1",60)
    for i in range(20):
        table,col,row=resource(i//2)
        submit(scheduler,base+10+i,f"BEGIN; UPDATE {table} SET {col} = {col} + 1 WHERE id = {row}; COMMIT;")
    for i in range(20):
        events.wait(f"M1 WAIT {base+10+i}",start)
    rng=random.Random(seed)
    victims=rng.sample(range(10),k)
    schedule=sorted((rng.uniform(.02,.20),i) for i in victims)
    origin=time.monotonic()
    for offset,i in schedule:
        time.sleep(max(0,origin+offset-time.monotonic()))
        scheduler.command(f"KILL {base+i}")
        events.wait(f"M2 KILL {base+i}",start)
    delays=[]
    running_delays=[]
    samples=[]
    for i in victims:
        killed,_=events.wait(f"M2 KILL {base+i}",start)
        pair=(2*i,2*i+1)
        # Only count kills whose lock actually had at least one waiting transaction.
        waiters_seen=[j for j in pair if any(ln.startswith(f"M1 WAIT {base+10+j} ") for _,ln in events.lines[start:])]
        if not waiters_seen:
            return None
        first_grant=None
        first_waiter=None
        for j in waiters_seen:
            granted,_=events.wait(f"M1 GRANT {base+10+j}",start,not_before=killed)
            if first_grant is None or granted<first_grant:
                first_grant=granted; first_waiter=j
        resumed,_=events.wait(f"M2 RUNNING {base+10+first_waiter}",start,not_before=first_grant)
        assert first_grant>=killed and resumed>=first_grant, "waiter resumed before its owner was killed"
        grant_ms=(first_grant-killed)/1_000_000
        run_ms=(resumed-killed)/1_000_000
        delays.append(grant_ms)
        running_delays.append(run_ms)
        samples.append((approach,k,base,base+i,len(waiters_seen),base+10+first_waiter,grant_ms,run_ms,timeout_ms))
    for i in range(10):
        if i not in victims: scheduler.command(f"RELEASE_HOLD {base+i}")
    for i in range(30):
        expected="ABORT" if i in victims else "COMMIT"
        scheduler.wait(lambda line,i=i,expected=expected:line==f"{expected} {base+i}",90)
    return (statistics.mean(delays) if delays else 0.0,
            statistics.mean(running_delays) if running_delays else 0.0,
            len(samples), samples)


def main():
    p=argparse.ArgumentParser()
    p.add_argument("--bin",required=True)
    p.add_argument("--repeats",type=int,default=5)
    p.add_argument("--timeout-ms",type=int,default=2000)
    p.add_argument("--output",type=Path,default=ROOT/"graphs")
    args=p.parse_args()
    if args.repeats<5 or not 2000<=args.timeout_ms<=5000:
        p.error("use at least five repeats and a timeout between 2000 and 5000 ms")
    assert not any(os.path.lexists(path) for path in PATHS), "DBLM FIFOs already exist"
    os.environ["DBLM_EVENT_RELIABLE"]="1"
    args.output.mkdir(parents=True,exist_ok=True)
    raw=[]
    per_kill=[]
    for approach in ("cleanup","timeout"):
        # The scheduler retains completed IDs, so start fresh before reaching its limit.
        batch=0
        events=None
        daemons=[]
        try:
            for rep in range(args.repeats):
                if batch==0:
                    events=TimedEvents()
                    # VIVA: the collector continuously drains this lossless measurement pipe.
                    os.set_blocking(events.write,True)
                    for name in ("lockd","queryd","schedd"):
                        options=("--tick-ms","10","--quantum","3","--commit-ms","0") if name=="schedd" else ()
                        daemons.append(Daemon(args.bin,name,events,*options))
                for n,k in enumerate((0,2,4,6,8,10)):
                    base=1000+batch*100
                    res=trial(daemons[2],events,base,k,args.timeout_ms,approach,3100+rep*6+n)
                    if res is None:
                        raise AssertionError(f"kill had no waiter in {approach} k={k} rep={rep+1}")
                    mean,run_mean,count,samples=res
                    raw.append((approach,k,rep+1,mean,run_mean,count,args.timeout_ms))
                    for row in samples:
                        per_kill.append((row[0],row[1],rep+1)+row[3:])
                    batch+=1
                    print(f"{approach} k={k} repeat={rep+1}: grant={mean:.1f} ms run={run_mean:.1f} ms ({count} kills)",flush=True)
                    if batch==30:
                        stop_all(daemons); daemons=[]; events.close(); events=None; batch=0
                        # Each batch uses a fresh scheduler and fresh IDs.
                        if n!=5:
                            raise AssertionError("batch boundary must align with a repeat")
        finally:
            if daemons: stop_all(daemons)
            if events: events.close()
    with (args.output/"extra_recovery_samples.csv").open("w",newline="") as f:
        w=csv.writer(f)
        w.writerow(("approach","k","repeat","victim","waiters_on_lock","first_waiter","grant_ms","running_ms","timeout_ms"))
        w.writerows(per_kill)
    with (args.output/"extra_recovery_raw.csv").open("w",newline="") as f:
        w=csv.writer(f); w.writerow(("approach","k","repeat","mean_ms","running_mean_ms","kills","timeout_ms")); w.writerows(raw)
    with (args.output/"extra_recovery.csv").open("w",newline="") as f:
        w=csv.writer(f); w.writerow(("approach","k","mean_ms","stddev_ms","running_mean_ms","running_stddev_ms","repetitions","timeout_ms"))
        for approach in ("cleanup","timeout"):
            for k in (0,2,4,6,8,10):
                values=[r[3] for r in raw if r[0]==approach and r[1]==k]
                rvalues=[r[4] for r in raw if r[0]==approach and r[1]==k]
                w.writerow((approach,k,statistics.mean(values),statistics.stdev(values),
                            statistics.mean(rvalues),statistics.stdev(rvalues),len(values),args.timeout_ms))
    print("PASS: recovery CSV, raw trial means, and per-kill samples written",flush=True)


if __name__=="__main__":
    main()
