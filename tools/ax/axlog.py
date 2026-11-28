#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axlog: JSONL transaction log writer and reader for the `ax` package manager.

Implements docs/ax/LOGGING.md (schema v1, draft 5 by L12-W05). Python 3 stdlib only.

Python API
----------
  LogWriter(path, txn=None, fsync=True, fsync_always=False, max_bytes=16 MiB, keep=8, user=None)
      .begin(op, targets=(), cmdline=None, dry_run=False, **extra) -> txn id
      .log(event, level=None, **fields)  # level defaults to info; warn for snapshot.restore with manifest_ok=false -> record dict   (any event, any extra fields)
      .phase(name)  name in PHASES (lock plan download verify snapshot stage commit post unlock)
      .commit(files=0)                                      (txn.commit, fsynced)
      .end(result, duration_ms=None, error=None)            (txn.end, fsynced)
      .close(); usable as a context manager
      Fields written on every line: v, ts, seq, event, level; plus txn (when set),
      pkg, ver, repo, channel, msg, pid, user when given. Other keyword
      arguments become extra top-level fields. msg/detail are truncated so a line
      stays under 4 KiB. URL credentials (://user:pass@) are stripped from all strings.
      seq continues from the last line of the file (per-file counter).
      A truncated last line left by a crash is terminated and a log.recover
      line (dropped_bytes) is written. The file is rotated (ax.jsonl -> .1 ... .8,
      first new line log.rotate) when over max_bytes, never mid-transaction.
  new_txn_id() -> "YYYYMMDDTHHMMSSZ-xxxxxx"
  default_log_path() -> $AX_LOG, else $XDG_STATE_HOME/ax/ax.jsonl (non-root test default)
  read_log(path, stats=None, strict=False) -> iterator of dict records
      Skips blank/invalid lines (incl. truncated final line); stats["skipped"] counts them.
      Unknown fields/events are passed through.
  filter_records(records, txn=, pkg=, event=, level= (minimum), since=, until=)
  transactions(records) -> list of summary dicts {txn, ts, op, targets, result, records},
      oldest first. result is the txn.end result, or "incomplete" (no txn.end).
  validate_record(rec) -> list of problem strings (empty if ok). Beyond the common fields it checks
      txn.end snapshot/snapshot_manifest_sha256 appear together, each manifest field only on
      its own event (snapshot_manifest_sha256: txn.end; manifest_sha256: snapshot.create/restore;
      manifest_ok: snapshot.restore), manifest hashes are 64 lowercase
      hex, manifest_ok is a bool.
  validate_file(path) -> list of problem strings (seq strictly increasing, ts form, ...)

CLI
---
  axlog.py [--log FILE] [--json] [--txn ID] [--pkg NAME] [--event NAME]
           [--level LEVEL] [--since TS] [--until TS] [--raw] [--check]
  Default: transaction summary, newest first (time, op, targets, result).
  --raw   print individual matching records (text); with --json as JSONL.
  --check run validate_file and exit 1 on problems.
  FILE defaults to $AX_LOG. Prints "skipped N" to stderr when lines were skipped.
"""
import argparse
import datetime
import fcntl
import json
import os
import re
import secrets
import sys

SCHEMA_VERSION = 1
LEVELS = ("debug", "info", "warn", "error")
_RANK = {n: i for i, n in enumerate(LEVELS)}
MAX_LINE = 4096
PHASES = ("lock", "plan", "download", "verify", "snapshot", "stage", "commit", "post", "unlock")
OPS = ("install", "remove", "upgrade", "rollback", "snapshot", "prune")
# Events in LOGGING.md draft 2. Informational only: readers and validators accept unknown events.
KNOWN_EVENTS = frozenset((
    "txn.begin", "txn.plan", "txn.phase", "txn.commit", "txn.end",
    "pkg.download", "pkg.verify", "pkg.install", "pkg.remove", "script.run",
    "config.keep", "config.merge", "config.replace", "config.axnew_written",
    "snapshot.create", "snapshot.skip", "snapshot.prune", "snapshot.restore", "service.restart",
    "pending.set", "pending.clear", "rollback.begin", "rollback.end", "repo.sync",
    "pin.set", "pin.clear", "pin.skip", "pin.override", "log.rotate", "log.recover",
    "key.import", "key.revoke", "key.unrevoke", "trust.change", "trust.override",
    "repo.add", "repo.remove", "repo.mirror_fail", "repo.serial_reset", "test.hook",
    "repo.fetch", "repo.fetch.fail", "repo.refresh"))
ERROR_CODES = ("E_LOCK", "E_NETWORK", "E_VERIFY", "E_RESOLVE", "E_DISK", "E_SCRIPT",
               "E_CONFLICT", "E_PIN", "E_TRUST", "E_SNAPSHOT", "E_CONFIG", "E_ROLLBACK", "E_INTERNAL")
TRUST_LEVELS = ("strict", "signed", "hash-only")
FSYNC_EVENTS = ("txn.begin", "txn.commit", "txn.end")
_TS_RE = re.compile(r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z$")
_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
# user:pass@ credentials, with or without a scheme: after "//", or at the start of a
# token (start of string or after whitespace/quote/bracket/separator). Removes "user:pass@".
_CRED_RE = re.compile(r"(?:(?<=//)|(?<![^\s\"'(\[{<=,;]))[^\s/:@\"'<>]+:[^\s/@\"'<>]*@")
_KNOWN_OPT = ("txn", "pkg", "ver", "repo", "channel", "msg", "pid", "user")


def _now():
    t = datetime.datetime.now(datetime.timezone.utc)
    return t.strftime("%Y-%m-%dT%H:%M:%S.") + "%03dZ" % (t.microsecond // 1000)


def new_txn_id():
    t = datetime.datetime.now(datetime.timezone.utc)
    return t.strftime("%Y%m%dT%H%M%SZ-") + secrets.token_hex(3)


def default_log_path():
    if os.environ.get("AX_LOG"):
        return os.environ["AX_LOG"]
    base = os.environ.get("XDG_STATE_HOME") or os.path.join(os.path.expanduser("~"), ".local", "state")
    return os.path.join(base, "ax", "ax.jsonl")


def _scrub(v):
    if isinstance(v, str):
        return _CRED_RE.sub("", v)
    if isinstance(v, list):
        return [_scrub(x) for x in v]
    if isinstance(v, dict):
        return {k: _scrub(x) for k, x in v.items()}
    return v


def _trunc(s, n):
    return s if len(s) <= n else s[:max(0, n - 3)] + "..."


def _encode(rec):
    return (json.dumps(rec, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")


def _last_line_info(path):
    """Return (last_seq, dropped_bytes_of_truncated_tail)."""
    try:
        size = os.path.getsize(path)
    except OSError:
        return 0, 0
    if size == 0:
        return 0, 0
    with open(path, "rb") as f:
        f.seek(max(0, size - 65536))
        tail = f.read()
    dropped = 0
    if not tail.endswith(b"\n"):
        cut = tail.rfind(b"\n")
        dropped = len(tail) - (cut + 1)
        tail = tail[:cut + 1]
    seq = 0
    for ln in reversed(tail.splitlines()):
        try:
            seq = int(json.loads(ln)["seq"])
            break
        except (ValueError, KeyError, TypeError):
            continue
    return seq, dropped


class LogWriter:
    def __init__(self, path, txn=None, fsync=True, fsync_always=False, max_bytes=16 * 1024 * 1024,
                 keep=8, user=None):
        self.path = os.fspath(path)
        self.txn = txn
        self.fsync = fsync  # False: never fsync (tests); True: fsync txn.begin/commit/end
        self.fsync_always = fsync_always  # also fsync every line
        self.max_bytes = max_bytes
        self.keep = keep
        self.user = user
        self._open_txn = txn is not None
        self._t0 = None
        d = os.path.dirname(self.path)
        if d:
            os.makedirs(d, mode=0o755, exist_ok=True)
        self._fd = None
        self._open()

    def _open(self):
        self._fd = os.open(self.path, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o644)
        fcntl.flock(self._fd, fcntl.LOCK_EX)
        try:
            self.seq, dropped = _last_line_info(self.path)
            if dropped:
                os.write(self._fd, b"\n")  # terminate the torn fragment; never rewrite
                self._write("log.recover", "warn", {"dropped_bytes": dropped}, locked=True)
        finally:
            fcntl.flock(self._fd, fcntl.LOCK_UN)

    def _rotate(self):
        os.close(self._fd)
        for i in range(self.keep - 1, 0, -1):
            src = "%s.%d" % (self.path, i)
            if os.path.exists(src):
                os.replace(src, "%s.%d" % (self.path, i + 1))
        os.replace(self.path, self.path + ".1")
        old = self.keep + 1
        if os.path.exists("%s.%d" % (self.path, old)):
            os.unlink("%s.%d" % (self.path, old))
        self._fd = os.open(self.path, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o644)
        self.seq = 0
        self._write("log.rotate", "info", {"previous": os.path.basename(self.path) + ".1"}, locked=True)

    def _write(self, event, level, fields, locked=False):
        self.seq += 1
        rec = {"v": SCHEMA_VERSION, "ts": _now(), "seq": self.seq, "event": event, "level": level}
        if self.txn and "txn" not in fields:
            rec["txn"] = self.txn
        if self.user and "user" not in fields:
            rec["user"] = self.user
        for k, v in fields.items():
            if v is not None:
                rec[k] = _scrub(v)
        line = _encode(rec)
        if len(line) > MAX_LINE:
            over = len(line) - MAX_LINE + 8
            for key in ("msg",):
                if isinstance(rec.get(key), str) and over > 0:
                    rec[key] = _trunc(rec[key], max(16, len(rec[key]) - over))
            err = rec.get("error")
            if len(_encode(rec)) > MAX_LINE and isinstance(err, dict) and isinstance(err.get("detail"), str):
                over = len(_encode(rec)) - MAX_LINE + 8
                err["detail"] = _trunc(err["detail"], max(16, len(err["detail"]) - over))
            line = _encode(rec)
            if len(line) > MAX_LINE:
                raise ValueError("record exceeds %d bytes after truncation" % MAX_LINE)
        os.write(self._fd, line)
        if self.fsync and (self.fsync_always or event in FSYNC_EVENTS):
            os.fsync(self._fd)
        return rec

    def log(self, event, level=None, **fields):
        if level is None:  # writer convention: a failed manifest check is a warning
            level = "warn" if event == "snapshot.restore" and fields.get("manifest_ok") is False else "info"
        if level not in _RANK:
            raise ValueError("bad level %r" % (level,))
        if not event or not isinstance(event, str):
            raise ValueError("event must be a non-empty string")
        if self._fd is None:
            raise ValueError("writer is closed")
        fcntl.flock(self._fd, fcntl.LOCK_EX)
        try:
            # seq is per file: resync in case another writer appended
            self.seq, _ = _last_line_info(self.path)
            if self.max_bytes and not self._open_txn and os.fstat(self._fd).st_size >= self.max_bytes:
                self._rotate()
            rec = self._write(event, level, fields)
        finally:
            if self._fd is not None:
                fcntl.flock(self._fd, fcntl.LOCK_UN)
        return rec

    def begin(self, op, targets=(), cmdline=None, dry_run=False, **extra):
        self.txn = self.txn or new_txn_id()
        self._t0 = datetime.datetime.now(datetime.timezone.utc)
        self.log("txn.begin", op=op, targets=list(targets), cmdline=cmdline, dry_run=dry_run, **extra)
        self._open_txn = True
        return self.txn

    def phase(self, phase, **extra):
        if phase not in PHASES:
            raise ValueError("bad phase %r" % (phase,))
        return self.log("txn.phase", level="debug", phase=phase, **extra)

    def commit(self, files=0, **extra):
        return self.log("txn.commit", files=files, **extra)

    def end(self, result, duration_ms=None, error=None, **extra):
        if duration_ms is None and self._t0 is not None:
            duration_ms = int((datetime.datetime.now(datetime.timezone.utc) - self._t0).total_seconds() * 1000)
        lvl = "error" if result in ("failed", "aborted") or error else "info"
        rec = self.log("txn.end", level=lvl, result=result, duration_ms=duration_ms, error=error, **extra)
        self._open_txn = False
        return rec

    def close(self):
        if self._fd is not None:
            os.close(self._fd)
            self._fd = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def read_log(path, stats=None, strict=False):
    if stats is not None:
        stats.setdefault("skipped", 0)
    with open(os.fspath(path), "r", encoding="utf-8", errors="replace") as f:
        for n, line in enumerate(f, 1):
            s = line.strip()
            if not s:
                continue
            try:
                rec = json.loads(s)
                if not isinstance(rec, dict):
                    raise ValueError("not an object")
            except ValueError as e:
                if strict:
                    raise ValueError("%s:%d: %s" % (path, n, e))
                if stats is not None:
                    stats["skipped"] += 1
                continue
            yield rec


def filter_records(records, txn=None, pkg=None, event=None, level=None, since=None, until=None):
    floor = _RANK[level] if level else None
    for r in records:
        if txn and r.get("txn") != txn:
            continue
        if pkg and r.get("pkg") != pkg:
            continue
        if event and r.get("event") != event:
            continue
        if floor is not None and _RANK.get(r.get("level"), 0) < floor:
            continue
        if since and r.get("ts", "") < since:
            continue
        if until and r.get("ts", "") > until:
            continue
        yield r


def transactions(records):
    out = {}
    for r in records:
        t = r.get("txn")
        if not t:
            continue
        s = out.setdefault(t, {"txn": t, "ts": r.get("ts"), "op": None, "targets": [],
                               "result": "incomplete", "records": []})
        s["records"].append(r)
        if r.get("event") == "txn.begin":
            s["ts"] = r.get("ts")
            s["op"] = r.get("op")
            s["targets"] = r.get("targets", [])
        elif r.get("event") == "txn.end":
            s["result"] = r.get("result", "unknown")
    return list(out.values())


def validate_record(rec):
    p = []
    for k, typ in (("v", int), ("ts", str), ("seq", int), ("event", str), ("level", str)):
        if k not in rec:
            p.append("missing %s" % k)
        elif not isinstance(rec[k], typ) or isinstance(rec[k], bool):
            p.append("bad type for %s" % k)
    if isinstance(rec.get("ts"), str) and not _TS_RE.match(rec["ts"]):
        p.append("ts not RFC 3339 UTC ms")
    if isinstance(rec.get("level"), str) and rec["level"] not in _RANK:
        p.append("bad level %r" % rec["level"])
    if _CRED_RE.search(json.dumps(rec, ensure_ascii=False)):
        p.append("credentials in line")
    ev = rec.get("event")
    # LOGGING.md draft 5: each manifest field is valid only on its own event(s)
    where = {"snapshot_manifest_sha256": ("txn.end",),
             "manifest_sha256": ("snapshot.create", "snapshot.restore"),
             "manifest_ok": ("snapshot.restore",)}
    for k, events in where.items():
        if k in rec and ev not in events:
            p.append("%s is only valid on %s" % (k, "/".join(events)))
    if ev == "txn.end" and ("snapshot" in rec) != ("snapshot_manifest_sha256" in rec):
        p.append("txn.end: snapshot and snapshot_manifest_sha256 must appear together")
    for k in ("snapshot_manifest_sha256", "manifest_sha256"):
        if k in rec and not (isinstance(rec[k], str) and _SHA256_RE.match(rec[k])):
            p.append("%s is not 64 lowercase hex characters" % k)
    if "manifest_ok" in rec and not isinstance(rec["manifest_ok"], bool):
        p.append("manifest_ok must be a bool")
    return p


def validate_file(path):
    probs, last = [], 0
    stats = {}
    for i, r in enumerate(read_log(path, stats), 1):
        for x in validate_record(r):
            probs.append("record %d: %s" % (i, x))
        s = r.get("seq")
        if isinstance(s, int) and s <= last:
            probs.append("record %d: seq %d not increasing" % (i, s))
        if isinstance(s, int):
            last = s
    if stats.get("skipped"):
        probs.append("%d unparseable line(s)" % stats["skipped"])
    return probs


def main(argv=None):
    ap = argparse.ArgumentParser(prog="axlog", description="Read an ax JSONL log")
    ap.add_argument("--log", default=None, help="log file (default $AX_LOG)")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--raw", action="store_true", help="show records, not transaction summary")
    ap.add_argument("--check", action="store_true", help="validate the file")
    ap.add_argument("--txn")
    ap.add_argument("--pkg")
    ap.add_argument("--event")
    ap.add_argument("--level", choices=LEVELS, help="minimum level")
    ap.add_argument("--since")
    ap.add_argument("--until")
    a = ap.parse_args(argv)
    path = a.log or os.environ.get("AX_LOG")
    if not path:
        ap.error("no log file: use --log FILE or set AX_LOG")
    if a.check:
        probs = validate_file(path)
        for x in probs:
            print(x)
        return 1 if probs else 0
    stats = {}
    recs = list(filter_records(read_log(path, stats), txn=a.txn, pkg=a.pkg, event=a.event,
                               level=a.level, since=a.since, until=a.until))
    if a.raw:
        for r in recs:
            if a.json:
                print(json.dumps(r, ensure_ascii=False, separators=(",", ":")))
            else:
                print("%s %-5s %s %s %s%s %s" % (r.get("ts"), r.get("level"), r.get("txn", "-"),
                      r.get("event"), r.get("pkg", ""), "-" + r["ver"] if r.get("ver") else "",
                      r.get("msg", "")))
    else:
        for s in reversed(transactions(recs)):
            if a.json:
                print(json.dumps({k: v for k, v in s.items() if k != "records"},
                                 ensure_ascii=False, separators=(",", ":")))
            else:
                print("%s %s %s %s %s" % (s["ts"], s["txn"], s["op"] or "-",
                                          ",".join(s["targets"]) or "-", s["result"]))
    if stats.get("skipped"):
        print("axlog: skipped %d line(s)" % stats["skipped"], file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
