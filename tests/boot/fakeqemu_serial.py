#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fake QEMU for test_serial_input.py: speaks only the -chardev socket,...,logfile= serial wiring.
FAKE_MODE: echo (prints AXV-INPUT READY, echoes 'AXV-INPUT GOT <line>', 'quit' -> DONE + exit 33),
           silent (never prints the prompt), deaf (prompt, reads, but never echoes GOT; exits 33 on quit),
           nosock (ignores the chardev: the feeder must report the missing socket)."""
import os
import socket
import sys
import time


def main(argv):
    cd = argv[argv.index("-chardev") + 1]
    kv = dict(p.split("=", 1) for p in cd.split(",")[1:] if "=" in p)
    mode = os.environ.get("FAKE_MODE", "echo")
    raw = open(kv["logfile"], "ab", buffering=0)
    conn = None

    class Log:   # like QEMU: bytes go to the socket client and (buffered, here direct) to the logfile
        def write(self, b):
            raw.write(b)
            if conn:
                conn.sendall(b)
    log = Log()
    if mode == "nosock":
        log.write(b"AXV-INPUT READY\n")
        time.sleep(60)
        return 0
    srv = socket.socket(socket.AF_UNIX)
    srv.bind(kv["path"])
    srv.listen(1)
    if mode == "silent":
        log.write(b"booting\n")
        time.sleep(60)
        return 0
    conn, _ = srv.accept()
    time.sleep(float(os.environ.get("FAKE_BOOT_S", "0.3")))
    log.write(b"\x1b[0mAXV-INPUT READY\r\n")
    buf = b""
    while True:
        d = conn.recv(4096)
        if not d:
            return 1
        buf += d
        while b"\n" in buf or b"\r" in buf:
            i = min(x for x in (buf.find(b"\n"), buf.find(b"\r")) if x >= 0)
            line, buf = buf[:i], buf[i + 1:]
            if line == b"quit":
                log.write(b"AXV-INPUT DONE\n")
                conn.close()      # real QEMU closes the socket at exit: the feeder is gone before run.sh cleans up
                time.sleep(0.5)
                os._exit(33)
            if mode == "echo":
                log.write(b"AXV-INPUT GOT " + line + b"\n")


if __name__ == "__main__":
    sys.exit(main(sys.argv))
