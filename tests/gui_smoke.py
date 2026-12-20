#!/usr/bin/env python3
"""Exercise the real Qt window offscreen and verify orderly shutdown."""
import argparse
import os
import queue
import signal
import subprocess
import tempfile
import threading
import time

from phase3_driver import PATHS


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", required=True)
    parser.add_argument("--snapshots")
    args = parser.parse_args()
    assert not any(os.path.lexists(path) for path in PATHS), "DBLM FIFOs already exist"
    command = [os.path.join(args.bin, "dblm_gui"), "--self-test"]
    if args.snapshots:
        command += ["--snapshots", args.snapshots]
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    messages = queue.Queue()
    with tempfile.TemporaryFile(mode="w+t") as errors:
        proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=errors,
                                text=True, env=env)

        def collect():
            for line in proc.stdout:
                messages.put(line.strip())
            messages.put(None)

        threading.Thread(target=collect, daemon=True).start()
        passed = False
        try:
            end = time.monotonic() + 60
            while time.monotonic() < end:
                try:
                    line = messages.get(timeout=max(0.1, end - time.monotonic()))
                except queue.Empty:
                    break
                if line is None:
                    break
                print(line, flush=True)
                if line == "GUI SELFTEST PASS":
                    passed = True
                    break
                if line == "GUI SELFTEST FAIL":
                    break
        finally:
            if proc.poll() is None:
                proc.send_signal(signal.SIGINT)
            try:
                code = proc.wait(timeout=20)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
                raise AssertionError("GUI shutdown timed out")
        errors.seek(0)
        log = errors.read()
        assert passed and code == 0, f"GUI exit {code}: {log[-5000:]}"
        assert not any(x in log for x in ("ERROR: AddressSanitizer", "ThreadSanitizer",
                                           "runtime error:")), log[-5000:]
    assert not any(os.path.lexists(path) for path in PATHS), "leftover FIFOs"
    states = subprocess.run(["ps", "-eo", "stat=,comm="], capture_output=True,
                            text=True, check=True).stdout
    names = {"lockd", "schedd", "queryd", "lm_audit", "txn_worker", "query_exec"}
    assert not any(x.split()[0].startswith("Z") and x.split()[1] in names
                   for x in states.splitlines() if len(x.split()) >= 2), "project zombie"
    print("PASS: offscreen GUI startup, scenarios, SIGINT shutdown, no zombies or FIFOs")


if __name__ == "__main__":
    main()
