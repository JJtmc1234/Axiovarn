#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""qmp_ctl.py SOCKET CMD [CMD...]: send QMP commands over a unix socket, print each reply as one JSON line.
Commands: system_powerdown | query-status | quit | wait-event:NAME (waits up to $QMP_WAIT s, default 20).
Exit 0 if every command got a non-error reply, 1 on QMP error/timeout, 2 usage/connect failure.
The socket must live in a private directory (run.sh makes one, path in $AXV_RUN_DIR/qmp.path)."""
import json, os, socket, sys, time

def main(argv):
    if len(argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    path, cmds = argv[1], argv[2:]
    wait = float(os.environ.get("QMP_WAIT", "20"))
    s = socket.socket(socket.AF_UNIX)
    deadline = time.time() + wait
    while True:
        try:
            s.connect(path)
            break
        except OSError as e:
            if time.time() > deadline:
                print("qmp_ctl: cannot connect to %s: %s" % (path, e), file=sys.stderr)
                return 2
            time.sleep(0.2)
    f = s.makefile("rw", buffering=1)
    s.settimeout(wait)
    def rd():
        line = f.readline()
        if not line:
            raise EOFError("qmp socket closed")
        return json.loads(line)
    try:
        rd()  # greeting
        f.write(json.dumps({"execute": "qmp_capabilities"}) + "\n")
        while "return" not in (m := rd()) and "error" not in m:
            pass
        rc = 0
        for c in cmds:
            if c.startswith("wait-event:"):
                name = c.split(":", 1)[1]
                while True:
                    m = rd()
                    if m.get("event") == name:
                        print(json.dumps(m)); break
                continue
            f.write(json.dumps({"execute": c}) + "\n")
            while True:
                m = rd()
                if "return" in m or "error" in m:
                    print(json.dumps(m))
                    if "error" in m: rc = 1
                    break
        return rc
    except (socket.timeout, EOFError) as e:
        print("qmp_ctl: %s" % e, file=sys.stderr)
        return 1

if __name__ == "__main__":
    sys.exit(main(sys.argv))
