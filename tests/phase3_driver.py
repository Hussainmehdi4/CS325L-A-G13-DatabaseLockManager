#!/usr/bin/env python3
"""Headless integration tests for G13. Run against Linux build executables."""
import argparse
import itertools
import os
import select
import signal
import struct
import subprocess
import tempfile
import threading
import time

OPS, REQ, GRANT, ABORT, RESULT = ["/tmp/dblm_" + n for n in
    ("txn_ops", "lock_req", "lock_grant", "lock_abort", "result")]
PATHS = (OPS, REQ, GRANT, ABORT, RESULT)
WIRE = struct.Struct("<IHHQQQQIIiI384s")
MAGIC = 0x44424C4D


def msg(kind, txn, age=0, gen=0, action=0, rid=0, mode=0, status=0, sql=""):
    return WIRE.pack(MAGIC, WIRE.size, kind, txn, rid, age, gen, action, mode,
                     status, 0, sql.encode())


def receive(fd, timeout=10):
    if not select.select([fd], [], [], timeout)[0]:
        raise AssertionError("FIFO read timed out")
    data = os.read(fd, WIRE.size)
    if len(data) != WIRE.size:
        raise AssertionError("short FIFO message")
    return WIRE.unpack(data)


class Events:
    def __init__(self):
        self.read, self.write = os.pipe()
        os.set_blocking(self.write, False)
        self.lines = []
        self.thread = threading.Thread(target=self.collect, daemon=True)
        self.thread.start()

    def collect(self):
        with os.fdopen(self.read) as stream:
            for line in stream:
                self.lines.append(line.strip())

    def close(self):
        os.close(self.write)
        self.thread.join(5)


class Daemon:
    def __init__(self, root, name, events, *args):
        self.log = tempfile.TemporaryFile(mode="w+t")
        env = os.environ.copy()
        env["DBLM_EVENT_FD"] = str(events.write)
        self.proc = subprocess.Popen([os.path.join(root, name), *args], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=self.log, text=True, bufsize=1,
            env=env, pass_fds=(events.write,))
        self.lines = []
        self.cv = threading.Condition()
        self.thread = threading.Thread(target=self.collect, daemon=True)
        self.thread.start()
        self.wait(lambda s: s == name + " ready")

    def collect(self):
        for line in self.proc.stdout:
            with self.cv:
                self.lines.append(line.strip())
                self.cv.notify_all()

    def wait(self, predicate, timeout=30, after=0):
        end = time.monotonic() + timeout
        with self.cv:
            while True:
                for line in self.lines[after:]:
                    if predicate(line):
                        return line
                if self.proc.poll() is not None or time.monotonic() >= end:
                    self.log.seek(0)
                    raise AssertionError(f"daemon timeout/exit {self.proc.returncode}: "
                                         f"{self.lines[-15:]} {self.log.read()[-4000:]}")
                self.cv.wait(0.1)

    def command(self, text):
        self.proc.stdin.write(text + "\n")
        self.proc.stdin.flush()

    def stop(self):
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGINT)
        try:
            code = self.proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
            raise AssertionError("daemon shutdown timed out")
        self.thread.join(2)
        self.log.seek(0)
        log = self.log.read()
        self.log.close()
        if code or "ThreadSanitizer" in log or "ERROR: AddressSanitizer" in log or "runtime error:" in log:
            raise AssertionError(f"daemon exit {code}: {log[-5000:]}")


def stop_all(daemons):
    errors = []
    for daemon in reversed(daemons):
        try:
            daemon.stop()
        except Exception as exc:
            errors.append(str(exc))
    if errors:
        raise AssertionError("; ".join(errors))


def start(root, events, order=("lockd", "queryd", "schedd"), tick="10"):
    daemons = []
    try:
        for name in order:
            args = ("--tick-ms", tick, "--quantum", "3") if name == "schedd" else ()
            daemons.append(Daemon(root, name, events, *args))
        return daemons, dict(zip(order, daemons))
    except Exception:
        stop_all(daemons)
        raise


def submit(scheduler, txn, script):
    scheduler.command(f"ADD {txn} {script}")


def committed(scheduler, txn, timeout=40):
    scheduler.wait(lambda line: line == f"COMMIT {txn}", timeout)


def integrated(root, events, stress):
    daemons, d = start(root, events)
    s = d["schedd"]
    try:
        # Both transactions retain their first X lock across RR slices.
        a = "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; " + \
            "SELECT * FROM accounts WHERE id = 1; " * 16 + \
            "UPDATE accounts SET bal = bal + 1 WHERE id = 2; COMMIT;"
        b = "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 2; " + \
            "SELECT * FROM accounts WHERE id = 2; " * 16 + \
            "UPDATE accounts SET bal = bal + 1 WHERE id = 1; COMMIT;"
        submit(s, 41, a)
        s.wait(lambda line: line == "PROGRESS 41 1")
        submit(s, 42, b)
        committed(s, 41, 90); committed(s, 42, 90)
        assert any(line.startswith("ABORT ") for line in s.lines)
        assert any(line.startswith("RESTART ") for line in s.lines)
        assert any(line.startswith("PREEMPT ") for line in s.lines)
        print("PASS: opposite-order deadlock, rollback, restart and both commits")
        submit(s, 43, "BEGIN; SELECT * FROM accounts WHERE id = 1; SELECT * FROM accounts WHERE id = 2; SELECT * FROM accounts; COMMIT;")
        committed(s, 43)
        s.wait(lambda line: line.startswith("ROWS 43 1 1,12|"))
        s.wait(lambda line: line.startswith("ROWS 43 2 2,22|"))
        print("PASS: committed balances exclude the aborted attempt")
        # Kill a live child after its write and verify recovery uses the original age.
        script = "BEGIN; UPDATE accounts SET bal = bal + 7 WHERE id = 1; " + \
            "SELECT * FROM accounts WHERE id = 1; " * 20 + "COMMIT;"
        submit(s, 44, script)
        start_line = s.wait(lambda line: line.startswith("START 44 "))
        s.wait(lambda line: line == "PROGRESS 44 1")
        os.kill(int(start_line.split()[2]), signal.SIGKILL)
        s.wait(lambda line: line == "RESTART 44")
        committed(s, 44, 60)
        submit(s, 45, "BEGIN; SELECT * FROM accounts WHERE id = 1; COMMIT;")
        committed(s, 45)
        s.wait(lambda line: line.startswith("ROWS 45 1 1,19|"))
        print("PASS: kill -9 reaped, rolled back and restarted without duplicate writes")
        # Runtime policy controls and all three seeded tables.
        d["lockd"].command("MODE waitdie")
        d["lockd"].wait(lambda line: line == "MODE waitdie")
        s.command("MODE sjf"); d["queryd"].command("MODE fifo")
        submit(s, 46, "BEGIN; SELECT * FROM employees WHERE id = 1; SELECT * FROM inventory WHERE id = 1; COMMIT;")
        committed(s, 46)
        s.wait(lambda line: line.startswith("ROWS 46 1 1,110|"))
        s.wait(lambda line: line.startswith("ROWS 46 2 1,210|"))
        d["queryd"].command("MODE lru"); s.command("MODE rr")
        print("PASS: runtime policy controls and seeded tables")
        for txn in range(1000, 1000 + stress):
            submit(s, txn, "BEGIN; SELECT * FROM accounts WHERE id = 1; COMMIT;")
            committed(s, txn)
        print(f"PASS: {stress} scripted transactions committed")
    finally:
        stop_all(daemons)


def contention(root, events):
    daemons, d = start(root, events)
    s = d["schedd"]
    try:
        # Two writers contend for one row. The second is blocked until commit.
        submit(s, 71, "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; " +
               "SELECT * FROM accounts WHERE id = 1; " * 12 + "COMMIT;")
        s.wait(lambda line: line == "PROGRESS 71 1")
        submit(s, 72, "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; COMMIT;")
        committed(s, 71); committed(s, 72)
        print("PASS: conflicting X locks serialize through commit")
        d["lockd"].command("MODE waitdie")
        d["lockd"].wait(lambda line: line == "MODE waitdie")
        submit(s, 73, "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 2; " +
               "SELECT * FROM accounts WHERE id = 2; " * 5 + "COMMIT;")
        s.wait(lambda line: line == "PROGRESS 73 1")
        submit(s, 74, "BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 2; COMMIT;")
        committed(s, 73); committed(s, 74, 60)
        assert "RESTART 74" in s.lines
        print("PASS: Wait-Die aborts and retries the younger requester")
    finally:
        stop_all(daemons)


def rollback_and_closed_fifo(root, events):
    os.mkfifo(OPS, 0o600)
    ops = os.open(OPS, os.O_RDWR | os.O_NONBLOCK)
    daemons = []
    result = None
    try:
        lock = Daemon(root, "lockd", events); daemons.append(lock)
        query = Daemon(root, "queryd", events); daemons.append(query)
        result = os.open(RESULT, os.O_RDWR | os.O_NONBLOCK)
        def statement(txn, index, sql, expected=0):
            os.write(ops, msg(1, txn, age=txn, action=index, sql=sql))
            response = receive(result)
            assert response[3] == txn and response[7] == index and response[9] == expected, response
            return response
        statement(6001, 0, "BEGIN")
        statement(6001, 1, "INSERT INTO accounts VALUES (9, 99)")
        statement(6001, 2, "DELETE FROM accounts WHERE id = 1")
        statement(6001, 3, "ROLLBACK")
        statement(6002, 0, "BEGIN")
        row = statement(6002, 1, "SELECT * FROM accounts WHERE id = 1")
        assert row[11].startswith(b"1,10")
        assert statement(6002, 2, "SELECT * FROM accounts WHERE id = 9")[10] == 0
        statement(6002, 3, "COMMIT")
        print("PASS: undo restores deleted rows and removes uncommitted inserts")
        lock.stop(); daemons.remove(lock)
        statement(6003, 0, "BEGIN")
        statement(6003, 1, "SELECT * FROM accounts WHERE id = 1", expected=3)
        assert query.proc.poll() is None
        print("PASS: closed lock_req reports failure without hanging")
    finally:
        stop_all(daemons)
        os.close(ops)
        if result is not None: os.close(result)
        if os.path.exists(OPS): os.unlink(OPS)


def cycles(root, events, count):
    orders = list(itertools.permutations(("lockd", "queryd", "schedd")))
    for i in range(count):
        # Simulate crash remnants before the first startup.
        if i == 0:
            for path in PATHS: os.mkfifo(path, 0o600)
        daemons, d = start(root, events, orders[i % len(orders)], tick="1")
        try:
            submit(d["schedd"], 8000 + i, "BEGIN; SELECT * FROM accounts WHERE id = 1; COMMIT;")
            committed(d["schedd"], 8000 + i)
        finally:
            stop_all(daemons)
        assert not any(os.path.lexists(p) for p in PATHS)
    print(f"PASS: {count} start/stop cycles, all startup orders and stale FIFOs")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", required=True)
    parser.add_argument("--stress", type=int, default=200)
    parser.add_argument("--cycles", type=int, default=20)
    args = parser.parse_args()
    if any(os.path.lexists(p) for p in PATHS):
        raise SystemExit("Refusing to run with existing DBLM FIFOs")
    events = Events()
    try:
        integrated(args.bin, events, args.stress)
        contention(args.bin, events)
        rollback_and_closed_fifo(args.bin, events)
        cycles(args.bin, events, args.cycles)
        events.close()
        names = {(line.split()[0], line.split()[1]) for line in events.lines if len(line.split()) == 5}
        required = {("M1", "WAIT"), ("M1", "DEADLOCK"), ("M2", "PREEMPT"),
                    ("M2", "RESTART"), ("M3", "ROLLBACK_ROW"), ("M3", "HIT"),
                    ("M3", "MISS"), ("M3", "EVICT")}
        assert required <= names, f"missing events: {required - names}"
        print("PASS: event stream includes locks, states, undo and buffer replacement")
        assert not any(os.path.lexists(p) for p in PATHS)
        print("PASS: SIGINT removed all five FIFOs")
        output = subprocess.run(["bash", "-c", "ps -ef | grep defunct"], capture_output=True, text=True).stdout
        print("$ ps -ef | grep defunct\n" + output, end="")
        states = subprocess.run(["ps", "-eo", "stat=,comm="], capture_output=True, text=True).stdout
        assert not any(x.split()[0].startswith("Z") and x.split()[1] in
                       ("lockd", "schedd", "queryd", "lm_audit", "txn_worker", "query_exec")
                       for x in states.splitlines() if len(x.split()) >= 2)
        print("PASS: no project zombies")
    finally:
        if events.thread.is_alive():
            events.close()
        for p in PATHS:
            if os.path.lexists(p): os.unlink(p)


if __name__ == "__main__":
    main()
