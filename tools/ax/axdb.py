# SPDX-License-Identifier: MIT
"""axdb: the installed-package database of ax (T039, owner L12-W03).

Layout under <root>/var/lib/ax/db/ (plain files, one directory per installed package):

    <name>/AXINFO     copy of the package's AXINFO (FORMAT.md 2)
    <name>/AXFILES    copy of the manifest (FORMAT.md 3), one line per payload member
    <name>/AXCONFIG   copy of the config declaration (FORMAT.md 4), absent if none
    <name>/STATE      `Key: value` lines: Reason (explicit|dep), Installed, Txn, Repo, Channel
    <name>/PRISTINE   one line per config file: `<sha256 of shipped file> <path>`

Two layers: RecordDb works on Record objects (texts kept verbatim). Db is the dict style
facade used by axtxn (W05) and axclient (W06): Db(root).get/put/delete/files/entries/names/
owner_of/installed, with root-relative file paths ("usr/bin/x") as in the transaction journal.

All path access goes through an axsandbox.Sandbox-like object (see SANDBOX API below); this
module never touches the host filesystem itself. The reverse owner map (installed path ->
package) is built in memory from the AXFILES copies and is always rebuildable.

Writes are atomic per package: the new record directory is written and fsynced under a
temporary name, then swapped in by rename. A crash leaves either the old or the new record,
and recover() cleans up the leftovers. The caller (axtxn) holds the transaction lock; Db does
no locking of its own.

SANDBOX API used (paths are root relative, no leading slash, e.g. "var/lib/ax/db/foo/AXINFO"):
    makedirs(path), open_write_atomic(path, mode=0o644) -> context manager (temp + fsync +
    rename + dir fsync), read_text(path), exists(path), isdir(path), listdir(path),
    rename(src, dst), rmtree(path), fsync_dir(path). Matches axsandbox.Sandbox (W01).
Errors from the sandbox (SandboxError) propagate unchanged.
"""

import hashlib
import re
from dataclasses import dataclass, field
from typing import Dict, List, NamedTuple, Optional

DB_DIR = "var/lib/ax/db"   # root relative, no leading slash (axsandbox convention)
NAME_RE = re.compile(r"^[a-z0-9][a-z0-9+._-]{0,63}$")
REASONS = ("explicit", "dep")
RECORD_FILES = ("AXINFO", "AXFILES", "AXCONFIG", "STATE", "PRISTINE")


class AxDbError(ValueError):
    pass


class FileEntry(NamedTuple):
    type: str      # f d l h
    mode: str      # four octal digits
    uid: int
    gid: int
    size: int
    sha256: str    # "-" for directories
    path: str      # absolute installed path
    target: str    # link target for l and h, else ""


def _unescape(s: str) -> str:
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s):
            n = s[i + 1]
            if n == "n":
                out.append("\n")
            elif n == "\\":
                out.append("\\")
            else:
                raise AxDbError("bad escape \\%s in path" % n)
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def parse_axfiles(text: str) -> List[FileEntry]:
    """Parse AXFILES (FORMAT.md 3). Raises AxDbError with the line number on any problem."""
    entries, seen = [], set()
    for n, line in enumerate(text.split("\n"), 1):
        if not line:
            continue
        parts = line.split(" ", 5)
        if len(parts) != 6:
            raise AxDbError("AXFILES line %d: expected 6 fields" % n)
        typ, mode, ids, size, digest, rest = parts
        if typ not in ("f", "d", "l", "h"):
            raise AxDbError("AXFILES line %d: bad type %r" % (n, typ))
        if not re.fullmatch(r"[0-7]{4}", mode):
            raise AxDbError("AXFILES line %d: bad mode %r" % (n, mode))
        m = re.fullmatch(r"(\d+):(\d+)", ids)
        if not m or not size.isdigit():
            raise AxDbError("AXFILES line %d: bad uid:gid or size" % n)
        if typ == "d":
            if digest != "-":
                raise AxDbError("AXFILES line %d: directory hash must be '-'" % n)
        elif not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise AxDbError("AXFILES line %d: bad sha256" % n)
        target = ""
        if typ in ("l", "h"):
            path_s, sep, target_s = rest.rpartition(" -> ")
            if not sep:
                raise AxDbError("AXFILES line %d: missing ' -> target'" % n)
            path, target = _unescape(path_s), _unescape(target_s)
        else:
            path = _unescape(rest)
        if not path.startswith("/") or "\x00" in path:
            raise AxDbError("AXFILES line %d: path must be absolute" % n)
        if path in seen:
            raise AxDbError("AXFILES line %d: duplicate path %s" % (n, path))
        seen.add(path)
        entries.append(FileEntry(typ, mode, int(m.group(1)), int(m.group(2)), int(size),
                                 digest, path, target))
    return entries


def parse_config_paths(text: str) -> List[str]:
    """Absolute paths from an AXCONFIG copy (flags and comments ignored here; the flag syntax
    is axmeta.parse_axconfig's job)."""
    out = []
    for line in text.split("\n"):
        line = line.strip()
        if line and not line.startswith("#"):
            out.append(line.split()[0])
    return out


def _kv(text: str) -> Dict[str, str]:
    d = {}
    for n, line in enumerate(text.split("\n"), 1):
        if not line:
            continue
        k, sep, v = line.partition(": ")
        if not sep or not k:
            raise AxDbError("STATE line %d: expected 'Key: value'" % n)
        d[k] = v
    return d


@dataclass
class Record:
    """One installed package. Texts are kept verbatim; parsed views are derived."""
    name: str
    version: str
    arch: str
    axinfo: str
    axfiles: str
    axconfig: str = ""
    reason: str = "explicit"
    installed: str = ""          # UTC YYYY-MM-DDTHH:MM:SSZ
    txn: str = ""
    repo: str = ""
    channel: str = ""
    pristine: Dict[str, str] = field(default_factory=dict)   # config path -> sha256 shipped

    @property
    def files(self) -> List[FileEntry]:
        return parse_axfiles(self.axfiles)

    @property
    def config_paths(self) -> List[str]:
        return parse_config_paths(self.axconfig)

    def validate(self) -> None:
        if not NAME_RE.match(self.name):
            raise AxDbError("bad package name %r" % self.name)
        if self.reason not in REASONS:
            raise AxDbError("bad reason %r" % self.reason)
        for label, v in (("version", self.version), ("arch", self.arch)):
            if not v or any(c in v for c in "\n\x00"):
                raise AxDbError("bad %s %r" % (label, v))
        for k in ("installed", "txn", "repo", "channel"):
            if "\n" in getattr(self, k):
                raise AxDbError("newline in %s" % k)
        paths = {e.path for e in self.files}      # also validates AXFILES
        for p in self.config_paths:
            if p not in paths:
                raise AxDbError("config path %s is not in AXFILES" % p)
        for p, h in self.pristine.items():
            if p not in set(self.config_paths):
                raise AxDbError("pristine hash for non-config path %s" % p)
            if not re.fullmatch(r"[0-9a-f]{64}", h):
                raise AxDbError("bad pristine hash for %s" % p)

    def state_text(self) -> str:
        lines = ["Reason: " + self.reason]
        for key, v in (("Installed", self.installed), ("Txn", self.txn),
                       ("Repo", self.repo), ("Channel", self.channel)):
            if v:
                lines.append("%s: %s" % (key, v))
        return "\n".join(lines) + "\n"

    def pristine_text(self) -> str:
        return "".join("%s %s\n" % (h, p) for p, h in sorted(self.pristine.items()))


class Conflict(NamedTuple):
    path: str
    owner: str


class RecordDb:
    """Record level API (Record objects). axtxn and axclient use the dict facade `Db` below."""
    def __init__(self, sandbox, base: str = DB_DIR):
        self.sb = sandbox
        self.base = base

    # ------------------------------------------------------------- setup and recovery
    def init(self) -> None:
        self.sb.makedirs(self.base)

    def recover(self) -> List[str]:
        """Clean up after a crash. `.new-*` (unfinished write) is deleted. `.old-X` (the
        previous record, set aside during a swap) is restored if X is missing, else deleted.
        Returns human readable actions."""
        actions = []
        if not self.sb.isdir(self.base):
            return actions
        names = self.sb.listdir(self.base)
        for n in names:
            if n.startswith(".new-"):
                self.sb.rmtree(self._p(n))
                actions.append("removed unfinished write " + n)
        for n in names:
            if n.startswith(".old-"):
                target = n[len(".old-"):]
                if self.sb.exists(self._p(target)):
                    self.sb.rmtree(self._p(n))
                    actions.append("removed stale backup " + n)
                else:
                    self.sb.rename(self._p(n), self._p(target))
                    actions.append("restored %s from %s" % (target, n))
        if actions:
            self.sb.fsync_dir(self.base)
        return actions

    # ------------------------------------------------------------- reading
    def _p(self, *parts: str) -> str:
        return "/".join([self.base.rstrip("/")] + list(parts))

    @staticmethod
    def _check_name(name: str) -> None:
        if not NAME_RE.match(name):
            raise AxDbError("bad package name %r" % name)

    def names(self) -> List[str]:
        if not self.sb.isdir(self.base):
            return []
        return [n for n in self.sb.listdir(self.base)
                if not n.startswith(".") and NAME_RE.match(n)]

    def has(self, name: str) -> bool:
        self._check_name(name)
        return self.sb.isdir(self._p(name))

    def get(self, name: str) -> Optional[Record]:
        self._check_name(name)
        d = self._p(name)
        if not self.sb.isdir(d):
            return None
        try:
            axinfo = self.sb.read_text(d + "/AXINFO")
            axfiles = self.sb.read_text(d + "/AXFILES")
            state = _kv(self.sb.read_text(d + "/STATE"))
        except FileNotFoundError as e:
            raise AxDbError("record %s is incomplete: %s" % (name, e))
        axconfig = self.sb.read_text(d + "/AXCONFIG") if self.sb.exists(d + "/AXCONFIG") else ""
        pristine = {}
        if self.sb.exists(d + "/PRISTINE"):
            for line in self.sb.read_text(d + "/PRISTINE").split("\n"):
                if line:
                    h, _, p = line.partition(" ")
                    pristine[p] = h
        info = _kv_axinfo(axinfo)
        if info.get("Name") != name:
            raise AxDbError("record %s: AXINFO Name is %r" % (name, info.get("Name")))
        rec = Record(name=name, version=info.get("Version", ""), arch=info.get("Arch", ""),
                     axinfo=axinfo, axfiles=axfiles, axconfig=axconfig,
                     reason=state.get("Reason", ""), installed=state.get("Installed", ""),
                     txn=state.get("Txn", ""), repo=state.get("Repo", ""),
                     channel=state.get("Channel", ""), pristine=pristine)
        return rec

    def all(self) -> List[Record]:
        return [r for r in (self.get(n) for n in self.names()) if r is not None]

    # ------------------------------------------------------------- owner map
    def owners(self) -> Dict[str, str]:
        """installed path -> package name. A path owned by two records is a database
        inconsistency and raises AxDbError (axclient `verify` reports it)."""
        m: Dict[str, str] = {}
        for rec in self.all():
            for e in rec.files:
                if e.type == "d":
                    continue         # directories may be shared between packages
                if e.path in m:
                    raise AxDbError("path %s owned by both %s and %s" % (e.path, m[e.path], rec.name))
                m[e.path] = rec.name
        return m

    def owner_of(self, path: str) -> Optional[str]:
        return self.owners().get(path)

    def find_conflicts(self, entries: List[FileEntry], ignore=()) -> List[Conflict]:
        """Paths in `entries` (non directories) already owned by an installed package that is
        not in `ignore` (packages removed or replaced in the same transaction)."""
        owners = self.owners()
        ig = set(ignore)
        return [Conflict(e.path, owners[e.path]) for e in entries
                if e.type != "d" and e.path in owners and owners[e.path] not in ig]

    # ------------------------------------------------------------- writing
    def put(self, rec: Record) -> None:
        """Insert or replace one package record atomically."""
        rec.validate()
        # AXINFO must agree with the record fields (the record is read back from AXINFO)
        info = _kv_axinfo(rec.axinfo)
        if (info.get("Name"), info.get("Version"), info.get("Arch")) != (rec.name, rec.version, rec.arch):
            raise AxDbError("AXINFO does not match record name, version and arch")
        self.sb.makedirs(self.base)
        new, old, final = self._p(".new-" + rec.name), self._p(".old-" + rec.name), self._p(rec.name)
        if self.sb.exists(new):
            self.sb.rmtree(new)
        self.sb.makedirs(new)
        files = [("AXINFO", rec.axinfo), ("AXFILES", rec.axfiles), ("STATE", rec.state_text())]
        if rec.axconfig:
            files.append(("AXCONFIG", rec.axconfig))
        if rec.pristine:
            files.append(("PRISTINE", rec.pristine_text()))
        for fname, text in files:
            with self.sb.open_write_atomic(new + "/" + fname) as f:
                f.write(text.encode("utf-8"))
        self.sb.fsync_dir(new)
        had_old = self.sb.exists(final)
        if had_old:
            if self.sb.exists(old):
                self.sb.rmtree(old)
            self.sb.rename(final, old)
        self.sb.rename(new, final)
        self.sb.fsync_dir(self.base)
        if had_old:
            self.sb.rmtree(old)
            self.sb.fsync_dir(self.base)

    def remove(self, name: str) -> bool:
        """Delete a record. The directory is renamed to `.old-<name>` first so a crash in the
        middle of the delete is undone or finished by recover(). Returns False if absent."""
        self._check_name(name)
        final, old = self._p(name), self._p(".old-" + name)
        if not self.sb.isdir(final):
            return False
        if self.sb.exists(old):
            self.sb.rmtree(old)
        self.sb.rename(final, old)
        self.sb.fsync_dir(self.base)
        self.sb.rmtree(old)
        self.sb.fsync_dir(self.base)
        return True


def _kv_axinfo(text: str) -> Dict[str, str]:
    """Top level `Key: value` pairs of an AXINFO text (continuation lines skipped). Enough to
    read Name, Version and Arch; full parsing and validation is axmeta.parse_axinfo's job."""
    d = {}
    for line in text.split("\n"):
        if not line or line.startswith((" ", "#")):
            if not line:
                break
            continue
        k, sep, v = line.partition(": ")
        if sep:
            d[k] = v
    return d


def sha256_text(s: str) -> str:
    return hashlib.sha256(s.encode("utf-8")).hexdigest()


# ====================================================================== dict facade

def _rel(path: str) -> str:
    return path.lstrip("/")


def _abs(path: str) -> str:
    return "/" + path.lstrip("/")


def _mode_str(m) -> str:
    if isinstance(m, int):
        return "%04o" % (m & 0o7777)
    m = str(m)
    if not re.fullmatch(r"[0-7]{3,4}", m):
        raise AxDbError("bad mode %r" % (m,))
    return m.rjust(4, "0")


def _esc(p: str) -> str:
    return p.replace("\\", "\\\\").replace("\n", "\\n")


def _axfiles_line(e) -> str:
    """One AXFILES line from an Entry dict {rel, kind, mode, sha256, config, target?, uid?, gid?,
    size?} or a (rel, sha256, mode) tuple (kind then defaults to f)."""
    if isinstance(e, dict):
        rel, kind, mode, digest = e["rel"], e.get("kind", "f"), e.get("mode", 0o644), e.get("sha256", "-")
        target, uid, gid, size = e.get("target", ""), e.get("uid", 0), e.get("gid", 0), e.get("size", 0)
    else:
        rel, digest, mode = e[0], e[1], e[2]
        kind, target, uid, gid, size = "f", "", 0, 0, 0
    kind = {"file": "f", "dir": "d", "symlink": "l", "link": "l", "hardlink": "h"}.get(kind, kind)
    if kind == "d":
        digest = "-"
    line = "%s %s %d:%d %d %s %s" % (kind, _mode_str(mode), uid, gid, size, digest, _esc(_abs(rel)))
    if kind in ("l", "h"):
        if not target:
            raise AxDbError("%s entry %s needs a target" % (kind, rel))
        line += " -> " + _esc(target)
    return line


def _entry_dict(fe: FileEntry, config: set) -> dict:
    return {"rel": _rel(fe.path), "kind": fe.type, "mode": int(fe.mode, 8), "sha256": fe.sha256,
            "size": fe.size, "uid": fe.uid, "gid": fe.gid, "target": fe.target,
            "config": fe.path in config}


_FACADE_KEYS = frozenset((("reason", "repo", "installed", "txn")))


class Db:
    """Dict style database used by axtxn and axclient. `root` is an axsandbox.Sandbox/Root (a
    plain path string is accepted and opened with axsandbox.Sandbox).

    Record dicts (get, installed) use the lower case attribute names of axmeta.Package (name,
    version, arch, summary, depends (list), ...) plus reason, repo, channel, installed, txn.
    File paths are root relative without a leading slash. put() accepts `info` keyed either by
    those attribute names or by AXINFO keys (Name, Version, ...), and `files` as a list of Entry
    dicts {rel, kind f|d|l|h, mode, sha256, config, target (required for l and h), uid, gid, size}
    or of (rel, sha256, mode) tuples (kind f, so tuples cannot restore directories or links:
    rollback should use entries()). Modes are ints or octal strings.
    """

    def __init__(self, root, base: str = DB_DIR):
        if isinstance(root, (str, bytes)) or hasattr(root, "__fspath__"):
            import axsandbox
            root = axsandbox.Sandbox(root)
        self.records = RecordDb(root, base)

    # -- reading
    def names(self) -> List[str]:
        return self.records.names()

    def has(self, name: str) -> bool:
        return self.records.has(name)

    @staticmethod
    def _as_dict(rec: Record) -> dict:
        import axmeta
        pkg = axmeta.parse_axinfo(rec.axinfo, strict=False)
        d = {k: getattr(pkg, k) for k in pkg.__dataclass_fields__ if k != "extra"}
        d.update(pkg.extra)
        d.update(name=rec.name, version=rec.version, arch=rec.arch, reason=rec.reason,
                 repo=rec.repo, channel=rec.channel, installed=rec.installed, txn=rec.txn)
        return d

    def get(self, name: str) -> Optional[dict]:
        rec = self.records.get(name)
        return None if rec is None else self._as_dict(rec)

    def installed(self) -> List[dict]:
        return [self._as_dict(r) for r in self.records.all()]

    def entries(self, name: str) -> List[dict]:
        """Full file entries (lossless: kind, target, uid, gid, size, config flag)."""
        rec = self.records.get(name)
        if rec is None:
            return []
        cfg = set(rec.config_paths)
        return [_entry_dict(e, cfg) for e in rec.files]

    def files(self, name: str) -> List[tuple]:
        """[(rel, sha256, mode)] for every non-directory member, mode as int."""
        return [(e["rel"], e["sha256"], e["mode"]) for e in self.entries(name) if e["kind"] != "d"]

    def owner_of(self, rel: str) -> Optional[str]:
        return self.records.owner_of(_abs(rel))

    # -- writing
    def put(self, name: str, info: dict, files, reason: str = "explicit", repo=None, channel=None,
            installed: str = "", txn: str = "") -> None:
        import axmeta
        d = {k: v for k, v in info.items() if k not in _FACADE_KEYS}   # state keys are not AXINFO
        d.setdefault("format", "1")
        for k in list(d):                      # list fields may arrive as "a >= 1, b" strings
            if axmeta.ATTR_BY_KEY.get(k, k) in axmeta.LIST_FIELDS:
                v = d[k]
                if isinstance(v, str):
                    try:
                        d[k] = axmeta._split_list(v, k)
                    except axmeta.AxMetaError as e:
                        raise AxDbError(str(e))
                elif isinstance(v, (list, tuple)) and all(isinstance(i, str) and i.strip() for i in v):
                    d[k] = [i.strip() for i in v]
                else:
                    raise AxDbError("%s must be a list of strings or a comma separated string" % k)
        pkg = axmeta.Package.from_dict(d)
        if pkg.name and pkg.name != name:
            raise AxDbError("info name %r does not match %r" % (pkg.name, name))
        pkg.name = name
        pkg.format = pkg.format or "1"
        lines = [_axfiles_line(e) for e in files]
        cfg, pristine = [], {}
        for e in files:
            if isinstance(e, dict) and e.get("config"):
                p = _abs(e["rel"])
                cfg.append(p)
                pristine[p] = e.get("sha256", "")
        rec = Record(name=name, version=pkg.version, arch=pkg.arch, axinfo=axmeta.render_axinfo(pkg),
                     axfiles="".join(l + "\n" for l in lines),
                     axconfig="".join(p + "\n" for p in cfg), reason=reason or "explicit",
                     installed=installed or (info.get("installed") or ""), txn=txn or (info.get("txn") or ""),
                     repo=repo or "", channel=channel or "", pristine=pristine)
        self.records.put(rec)

    def delete(self, name: str) -> bool:
        return self.records.remove(name)

    remove = delete

    def recover(self) -> List[str]:
        return self.records.recover()

    def init(self) -> None:
        self.records.init()
