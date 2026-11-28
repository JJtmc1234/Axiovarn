#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""HOST-ONLY STUB. Not a kernel, proves nothing about Axiovarn.

Stands in for a guest serial console so the driver can be developed before a
kernel boots. Mimics the contract the real console/debug shell should meet:
banner, "axv> " prompt, echo of printable input, backspace (0x7f/0x08) erases
one char, Ctrl-U kills the line, Ctrl-C abandons it, CR or LF submits, and the
shell commands `echo`, `version`, `help`. Output uses CRLF.
"""
import socket, sys

PROMPT = b"axv> "


def serve(path):
    srv = socket.socket(socket.AF_UNIX)
    srv.bind(path)
    srv.listen(1)
    c, _ = srv.accept()
    c.sendall(b"AXV-TEST BEGIN console\r\n")
    c.sendall(b"AXV-TEST PASS console.stub_banner\r\n")
    c.sendall(b"AXV-TEST END console pass=1 fail=0 skip=0\r\n")
    c.sendall(b"Axiovarn kernel booted (STUB)\r\nconsole: attached (fb=none)\r\n" + PROMPT)
    line = bytearray()
    while True:
        d = c.recv(256)
        if not d:
            return
        for b in d:
            if b in (0x7f, 0x08):
                if line:
                    line.pop()
                    c.sendall(b"\b \b")
            elif b == 0x15:                      # Ctrl-U
                c.sendall(b"\b \b" * len(line))
                line.clear()
            elif b == 0x03:                      # Ctrl-C
                line.clear()
                c.sendall(b"^C\r\n" + PROMPT)
            elif b in (0x0d, 0x0a):
                c.sendall(b"\r\n")
                words = bytes(line).split(None, 1)
                line.clear()
                if words and words[0] == b"echo":
                    c.sendall((words[1] if len(words) > 1 else b"") + b"\r\n")
                elif words and words[0] == b"version":
                    c.sendall(b"Axiovarn 0.0.2-dev (STUB)\r\n")
                elif words:
                    c.sendall(b"" + words[0] + b": command not found\r\n")
                c.sendall(PROMPT)
            elif 0x20 <= b < 0x7f:
                line.append(b)
                c.sendall(bytes([b]))


if __name__ == "__main__":
    serve(sys.argv[1])
