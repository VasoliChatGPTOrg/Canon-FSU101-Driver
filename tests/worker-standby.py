"""Exercise the real worker request loop with a simulated optical transport on Windows."""
import os
import queue
import struct
import subprocess
import sys
import threading
import time

MAGIC = 0x32555346
REQUEST = struct.pack("<13I", MAGIC, 1, 300, 0, 0, 0, 160, 160, 110, 128, 0, 0, 0)


def scan(worker):
    worker.stdin.write(REQUEST)
    worker.stdin.flush()
    assert struct.unpack("<4I", worker.stdout.read(16)) == (MAGIC, 0, 40, 40)
    pixels = worker.stdout.read(40 * 40)
    assert len(pixels) == 1600 and min(pixels) > 180


def events(stream, result):
    for line in stream:
        result.put((time.monotonic(), line.strip()))


def main():
    worker = subprocess.Popen([os.path.abspath(sys.argv[1]), "--worker"],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    records = queue.Queue()
    threading.Thread(target=events, args=(worker.stderr, records), daemon=True).start()
    try:
        scan(worker)
        # A second request must reset the two-minute inactivity timer.
        time.sleep(3)
        scan(worker)
        start = time.monotonic()
        # Visible clients periodically sample START. This must not keep
        # the lamp, stepper drive or calibration warm.
        poll = struct.pack("<13I", MAGIC, 2, *([0] * 11))
        while records.empty() and time.monotonic()-start < 140:
            worker.stdin.write(poll)
            worker.stdin.flush()
            magic, status, raw, reserved = struct.unpack("<4I", worker.stdout.read(16))
            assert (magic, status, reserved) == (MAGIC, 0, 0) and raw in (0x54, 0x5c)
            time.sleep(0.5)
        entered, line = records.get(timeout=2)
        assert line == b"Fixture standby 0" and 119 <= entered - start <= 135, (line, entered - start)
        scan(worker)
        worker.stdin.close()
        assert worker.wait(timeout=10) == 0
        assert records.get(timeout=2)[1] == b"Fixture standby 0"
        print("Worker entered optical standby after %.1f idle seconds and delivered a new page after wake."
              % (entered - start))
    finally:
        if worker.poll() is None:
            worker.kill()
            worker.wait()


if __name__ == "__main__":
    main()
