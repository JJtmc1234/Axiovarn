#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axtxn: transaction engine for the `ax` package manager (docs/ax/TRANSACTIONS.md).

Python 3 stdlib only. Works on a rootfs DIRECTORY (`root`), never implicitly on the host root.
Phase 1 scope: install, remove, upgrade (install of a newer version) of local packages.
Snapshots are only the `undo/` area (config snapshots, services, pending state are later work).

Public API
----------
  Txn(root, op, targets, backend, log_path=None, yes=True, dry_run=False, strict=False,
      fail_at=None, fsync=True)
      op       "install" | "remove" | "upgrade"
      targets  list of package names (as typed by the user), logged in txn.begin
      backend  object with the methods of Backend below
      fail_at  failure injection for tests, "<phase>" or "commit:<n>" (n = 0-based step index,
               raises just before step n runs). Also read from env AX_TXN_FAIL_AT when None.
               Injected failure is E_INTERNAL "injected failure".
      .run() -> Result(txn, result, code, exit, error, steps)
               result: ok | failed | rolled_back | aborted ; exit per L12 contract: 0 ok, 1 other
               failure (incl. E_ROLLBACK), 3 E_LOCK, 4 E_VERIFY/E_TRUST, 5 E_SANDBOX (raised by backend)
               Never raises TxnError; unexpected exceptions become E_INTERNAL.
  recover(root, backend, log_path=None) -> list of (txn, result)   crash recovery, takes the lock.
  paths(root) -> dict of state paths (lock, journal, staging, snapshots, log)

Backend (duck typed; fakes are fine in tests)
---------------------------------------------
  b.root                  object with .path and .abs(rel) (axsandbox.Root); b.root.abs raises on escape
  b.plan(op, targets)     -> list of items, dict(name, version, archive, sha256, repo, channel,
                             reason, action) where action is "install" | "remove" | "skip";
                             raises TxnError(E_RESOLVE|E_PIN|E_CONFIG, msg)
  b.fetch(item)           -> path of the archive in <root>/var/cache/ax/pkg (download phase);
                             raises TxnError(E_NETWORK, msg)
  b.verify(item, path)    -> (ok, code, msg, trust)  code E_VERIFY | E_TRUST when not ok
  b.extract(item, path, stagedir) -> Manifest dict {"info": {...}, "files": [Entry dict]}
                             Entry: rel, kind f|d|l, mode, sha256, config(bool)
  b.place(entry, stagedir, undo_dir)       atomic, replaced file moved to undo_dir first
  b.unplace(rel, undo_dir)
  b.undo_place(rel, undo_dir) / b.undo_unplace(rel, undo_dir)
  b.owner_of(rel) -> name|None ; b.get(name) -> truthy|None ; b.files(name) -> [(rel, ...)]
  b.db_prev(name) -> JSON-able snapshot of the installed record or None (journaled for rollback)
  b.db_put(name, manifest, item, txn)   install/replace the record (axdb.Record built from the
                          manifest, which carries "axinfo", "axfiles", "axconfig" texts verbatim)
  b.db_restore(name, prev)              put back a db_prev() result
  b.db_delete(name)
  b.sweep()   optional; called under the lock before the journal is written and in recover()
  Ready-made adapters: DbAdapter(axdb.Db), StageAdapter(root).
  Backend errors are TxnError or any exception with a `.code` attribute holding an E_* code.

Test-only pause hook (ignored unless AX_ALLOW_TEST_HOOKS=1; logs a warn event `test.hook`)
  AX_TXN_PAUSE_AT=<phase name | commit:N>  AX_TXN_PAUSE_FILE=<path>
  When that point is reached (same points as fail_at; "commit:N" = before step N) the file is
  created (fsynced) and the process sleeps until killed, so a test can wait for the file and
  then SIGKILL the process, and call recover().

Scripts (phase 1: no chroot): pre-* run at the start of commit, before any file changes (a failure
  aborts: result failed, E_SCRIPT, root untouched); post-* run in the post phase (a failure is logged
  as script.run level error and added to Result.warnings, the commit stays; with strict=True it rolls
  back). Hook choice: install -> pre/post-install, an already installed package -> pre/post-upgrade
  (AX_OLD_VERSION), remove -> pre/post-remove; no substitution. cwd=root, env PATH, AX_ROOT, AX_TXN,
  AX_PKG, AX_VERSION, AX_OLD_VERSION; timeout script_timeout (120 s). Installed copies live in
  <root>/var/lib/ax/scripts/<pkg>/ (journal steps hooks_put / hooks_del; post-remove runs from undo/).

Snapshot (phase 5, in the lock, after verify, snapshots_auto=True): <root>/var/lib/ax/snapshots/<txn>/ (0700)
  with manifest.json (written last), pins.conf, etc-ax/, config/<pkg>/<rel> (live config files of the
  affected installed packages), undo/. Logs snapshot.create (manifest_sha256) and puts snapshot and
  snapshot_manifest_sha256 on txn.end. Rollback logs snapshot.restore (manifest_ok) and refuses
  (E_SNAPSHOT reason manifest-hash, reported as E_ROLLBACK, journal kept) on a hash mismatch.
  snapshots_auto=False logs snapshot.skip (warn) and adds a Result warning. Not done in phase 1:
  retention/pruning, free-space guard, snapshots.required, manual snapshot/restore commands.

Dry run (dry_run=True): plan only; no lock, sweep, journal or tmpdirs log, nothing under the root changes
  except lines appended to the log (txn.begin dry_run=true, txn.plan, txn.end ok).

Journal  <root>/var/lib/ax/journal/<txn>.json  (written atomically after every change)
  {"v":1, "txn", "op", "targets", "pid", "state", "phase", "items":[...], "steps":[...]}
  state: "running" | "done"   (done = txn.end written; recovery ignores done journals)
  phase: last phase entered (lock plan download verify snapshot stage commit post unlock)
  Step names (published for tests): "place", "unplace", "dbput", "dbdel". Order in commit:
         all place, then unplace (deepest path first), then dbput/dbdel. Failure injection
         "commit:<n>" fires before step n. Phase names as in TRANSACTIONS.md.
  steps (commit phase), each {"i", "op": place|unplace|dbput|dbdel, "rel"|"name", "started": bool, "done": bool,
         "prev": {...}  for db steps (captured with "started"): the previous record, null if none}
  result: set with state "done": ok | failed | rolled_back | aborted

Lock  <root>/var/lib/ax/lock : flock(LOCK_EX|LOCK_NB), file holds "pid txn". Held -> E_LOCK, exit 3.
A test can hold it with fcntl.flock from another open() of that file (even in the same process).

Events logged through axlog.LogWriter: txn.begin, txn.phase (debug), txn.plan, pkg.download,
pkg.verify, pkg.install, pkg.remove, txn.commit, rollback.begin, rollback.end, txn.end.
"""
import fcntl
import json
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import axlog  # noqa: E402

EXIT = {"ok": 0, "failed": 1, "rolled_back": 1, "aborted": 1}
# L12 contract exit codes: 3 lock held, 4 trust/verify failure, 5 sandbox refusal, else 1.
EXIT_BY_CODE = {"E_LOCK": 3, "E_VERIFY": 4, "E_TRUST": 4, "E_SANDBOX": 5}


SCRIPT_TIMEOUT = 120
HOOKS = ("pre-install", "post-install", "pre-upgrade", "post-upgrade", "pre-remove", "post-remove")


class TxnError(Exception):
    nothing_changed = False  # set on errors raised before any commit step touched the root

    def __init__(self, code, msg, detail=None, reason=None):
        Exception.__init__(self, "%s: %s" % (code, msg))
        self.code, self.msg, self.detail, self.reason = code, msg, detail, reason

    def obj(self):
        o = {"code": self.code, "msg": self.msg, "detail": self.detail or self.msg}
        if self.reason:
            o["reason"] = self.reason
        return o


class Result(object):
    def __init__(self, txn, result, error=None, steps=0, exit=None, warnings=()):
        self.txn, self.result, self.error, self.steps = txn, result, error, steps
        self.warnings = list(warnings)
        self.code = error["code"] if error else None
        self.exit = exit if exit is not None else EXIT_BY_CODE.get(self.code, EXIT[result])

    def __repr__(self):
        return "Result(%s %s %s exit=%d)" % (self.txn, self.result, self.code, self.exit)


def _manifest_hash(root, txn):
    import hashlib
    path = os.path.join(paths(root)["snapshots"], txn, "manifest.json")
    try:
        with open(path, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest()
    except OSError:
        return None


def _tree_bytes(d):
    n = 0
    for dp, _dn, fn in os.walk(d):
        for f in fn:
            try:
                n += os.lstat(os.path.join(dp, f)).st_size
            except OSError:
                pass
    return n


def _hooks_dir(root, name):
    return os.path.join(root, "var/lib/ax/scripts", _check_name("package name", name, NAME_RE))


def _hooks_del(root, undo, name):
    """Move the installed hook copy into undo/ (idempotent)."""
    dst, keep = _hooks_dir(root, name), os.path.join(undo, "hooks-" + name)
    if os.path.isdir(dst):
        _rmtree(root, keep)
        _mkdirs(root, undo, 0o700)
        _rename(root, dst, keep)


def _hooks_put(root, undo, name, src):
    dst = _hooks_dir(root, name)
    tmp = dst + ".new"
    _guard(root, src, dst, tmp)
    _mkdirs(root, os.path.dirname(dst))
    _rmtree(root, tmp)
    shutil.copytree(src, tmp)
    _hooks_del(root, undo, name)
    _rename(root, tmp, dst)


def _hooks_undo(root, undo, name):
    """Back to the state before hooks_put/hooks_del: drop the current copy, restore the saved one."""
    dst, keep = _hooks_dir(root, name), os.path.join(undo, "hooks-" + name)
    _rmtree(root, dst)
    _rmtree(root, dst + ".new")
    if os.path.isdir(keep):
        _mkdirs(root, os.path.dirname(dst))
        _rename(root, keep, dst)


def paths(root):
    root = os.fspath(root)
    st = os.path.join(root, "var/lib/ax")
    return {"lock": os.path.join(st, "lock"), "journal": os.path.join(st, "journal"),
            "staging": os.path.join(st, "staging"), "snapshots": os.path.join(st, "snapshots"),
            "log": os.path.join(root, "var/log/ax/ax.jsonl")}


def _as_txn_error(e):
    if isinstance(e, TxnError):
        return e
    code = getattr(e, "code", None)
    if isinstance(code, str) and code.startswith("E_"):
        return TxnError(code, getattr(e, "msg", None) or str(e))
    return TxnError("E_INTERNAL", "%s: %s" % (type(e).__name__, e))


NAME_RE = re.compile(r"^[a-z0-9][a-z0-9+._-]{0,63}$")
TXN_RE = re.compile(r"^\d{8}T\d{6}Z-[0-9a-f]{6}$")


def _inside(root, path, strict=False):
    """True if `path`, with symlinks resolved, is under the real `root` (strict: not root itself)."""
    rr = os.path.realpath(os.fspath(root))
    rp = os.path.realpath(os.fspath(path))
    return rp.startswith(rr + os.sep) or (not strict and rp == rr)


def _guard(root, *ps, **kw):
    """Refuse (E_SANDBOX) any path that is not under the root. Called before every mutation."""
    for p in ps:
        if not _inside(root, p, kw.get("strict", True)):
            raise TxnError("E_SANDBOX", "refusing path outside the root: %r" % (os.fspath(p),))


def _check_name(kind, v, rx):
    if not isinstance(v, str) or not rx.match(v):
        raise TxnError("E_SANDBOX", "refusing unsafe %s %r" % (kind, v))
    return v


def _rmtree(root, path):
    _guard(root, path)
    shutil.rmtree(path, ignore_errors=True)


def _rename(root, a, b):
    _guard(root, a, b)
    os.rename(a, b)


def _mkdirs(root, path, mode=0o755):
    _guard(root, path, strict=False)
    os.makedirs(path, mode=mode, exist_ok=True)


def _write_json_atomic(root, path, obj):
    tmp = path + ".tmp"
    _guard(root, path, tmp)
    with open(tmp, "w") as f:
        json.dump(obj, f, sort_keys=True)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


class _Lock(object):
    def __init__(self, path):
        self.path, self.fd = path, None

    def take(self, txn):
        os.makedirs(os.path.dirname(self.path), mode=0o755, exist_ok=True)
        fd = os.open(self.path, os.O_RDWR | os.O_CREAT, 0o644)
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            try:
                holder = os.pread(fd, 128, 0).decode("ascii", "replace").strip()
            finally:
                os.close(fd)
            raise TxnError("E_LOCK", "another ax transaction holds the lock",
                           "lock %s held by: %s" % (self.path, holder or "unknown"))
        os.ftruncate(fd, 0)
        os.write(fd, ("%d %s\n" % (os.getpid(), txn)).encode())
        self.fd = fd

    def release(self):
        if self.fd is not None:
            os.close(self.fd)  # closing drops the flock
            self.fd = None


class Txn(object):
    def __init__(self, root, op, targets, backend, log_path=None, yes=True, dry_run=False,
                 strict=False, fail_at=None, fsync=True, script_timeout=SCRIPT_TIMEOUT,
                 snapshots_auto=True):
        if op not in ("install", "remove", "upgrade"):
            raise ValueError("bad op %r" % (op,))
        self.root = os.fspath(root)
        self.op, self.targets, self.b = op, list(targets), backend
        self.p = paths(self.root)
        if log_path is None:  # default log lives under the root: never through a symlink out of it
            _guard(self.root, self.p["log"])
        self.log = axlog.LogWriter(log_path or self.p["log"], fsync=fsync)
        self.yes, self.dry_run, self.strict = yes, dry_run, strict
        self.snapshots_auto, self.snap_hash = snapshots_auto, None
        self.script_timeout, self.warnings, self.hookdirs = script_timeout, [], {}
        self.fail_at = fail_at if fail_at is not None else os.environ.get("AX_TXN_FAIL_AT") or None
        self.lock = _Lock(self.p["lock"])
        self.txn = self.log.txn = axlog.new_txn_id()
        self.items, self.j, self.undo, self.mans = [], None, None, {}
        self.stagedir = os.path.join(self.p["staging"], self.txn)

    # ---- helpers
    def _inject(self, where):
        self._pause(where)
        if self.fail_at == where:
            raise TxnError("E_INTERNAL", "injected failure at %s" % where)

    def _pause(self, where):
        """Test-only: AX_TXN_PAUSE_AT=<where> + AX_TXN_PAUSE_FILE, needs AX_ALLOW_TEST_HOOKS=1."""
        if os.environ.get("AX_TXN_PAUSE_AT") != where or os.environ.get("AX_ALLOW_TEST_HOOKS") != "1":
            return
        pf = os.environ.get("AX_TXN_PAUSE_FILE")
        if not pf:
            return
        self.log.log("test.hook", level="warn", msg="TEST HOOK ACTIVE: pausing at %s until killed" % where,
                     where=where)
        fd = os.open(pf, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        os.fsync(fd)
        os.close(fd)
        while True:
            time.sleep(3600)

    def _save(self):
        if self.dry_run:
            return  # a dry run writes nothing under the root except the log
        _write_json_atomic(self.root, os.path.join(self.p["journal"], self.txn + ".json"), self.j)

    def _phase(self, name):
        self.log.phase(name)
        self.j["phase"] = name
        self._save()
        self._inject(name)

    # ---- run
    def _run_dry(self):
        """Read-only: no lock, no sweep, no journal, no tmpdirs log. Only plan; log lines only."""
        try:
            self.log.begin(self.op, self.targets, dry_run=True)
            self.j = {"phase": "lock", "steps": []}
            self._phase("lock")
            self._plan()
            self._phase("unlock")
            self.log.end("ok")
            return Result(self.txn, "ok")
        except Exception as e:
            te = _as_txn_error(e)
            self.log.end("failed", error=te.obj())
            return Result(self.txn, "failed", te.obj())
        finally:
            self.log.close()

    def run(self):
        if self.dry_run:
            return self._run_dry()
        try:
            _guard(self.root, *[self.p[k] for k in ("lock", "journal", "staging", "snapshots")])
            self.lock.take(self.txn)
        except TxnError as e:
            self.log.begin(self.op, self.targets, dry_run=self.dry_run)
            self.log.end("failed", error=e.obj())
            self.log.close()
            return Result(self.txn, "failed", e.obj(), exit=None)
        try:
            return self._run_locked()
        finally:
            self.lock.release()
            self.log.close()

    def _run_locked(self):
        _mkdirs(self.root, self.p["journal"])
        try:
            recover(self.root, self.b, self.log.path, _locked=True)
            _sweep(self.b)
        except Exception as e:  # recovery must not hide the real command; report and stop
            te = _as_txn_error(e)
            self.log.begin(self.op, self.targets, dry_run=self.dry_run)
            self.log.end("failed", error=te.obj())
            return Result(self.txn, "failed", te.obj(), exit=None)
        self.log.begin(self.op, self.targets, dry_run=self.dry_run)
        self.j = {"v": 1, "txn": self.txn, "op": self.op, "targets": self.targets, "pid": os.getpid(),
                  "state": "running", "phase": "lock", "items": [], "steps": []}
        self._save()
        self.undo = os.path.join(self.p["snapshots"], self.txn, "undo")
        try:
            self._phase("lock")
            self._plan()
            if self.dry_run or not [i for i in self.items if i["action"] != "skip"]:
                return self._finish("ok")
            self._download()
            self._verify()
            self._snapshot()
            self._stage()
            self._commit()
            self._post()
            return self._finish("ok")
        except Exception as e:
            te = _as_txn_error(e)
            return self._fail(te)

    def _plan(self):
        self._phase("plan")
        self.items = self.b.plan(self.op, self.targets)
        for it in self.items:
            _check_name("package name", it.get("name"), NAME_RE)
        self.j["items"] = self.items
        plan = {"add": [], "remove": [], "upgrade": []}
        for i in self.items:
            old = (self.b.get(i["name"]) or {}).get("version") if i["action"] != "skip" else None
            if i["action"] == "remove":
                plan["remove"].append({"pkg": i["name"], "ver": i.get("version")})
            elif i["action"] == "install" and old:
                plan["upgrade"].append({"pkg": i["name"], "ver": i["version"], "from": old})
            elif i["action"] == "install":
                plan["add"].append({"pkg": i["name"], "ver": i["version"]})
        self.log.log("txn.plan", **plan)
        self._save()
        if self.dry_run:
            return
        if not self.yes:
            raise TxnError("E_INTERNAL", "confirmation required (pass yes=True)")

    def _download(self):
        self._phase("download")
        for it in self.items:
            if it["action"] != "install":
                continue
            it["path"] = self.b.fetch(it)
            self.log.log("pkg.download", pkg=it["name"], ver=it["version"], repo=it.get("repo"))
        self._save()

    def _verify(self):
        self._phase("verify")
        for it in self.items:
            if it["action"] != "install":
                continue
            ok, code, msg, trust = self.b.verify(it, it["path"])
            self.log.log("pkg.verify", level="info" if ok else "error", pkg=it["name"], ver=it["version"],
                         ok=bool(ok), trust=trust, reason=None if ok else (msg or "verification failed"))
            if not ok:
                raise TxnError(code or "E_VERIFY", msg or "verification failed")

    def _stage(self):
        self._phase("stage")
        _mkdirs(self.root, self.stagedir, 0o700)
        mine = set(i["name"] for i in self.items)
        self.mine = mine
        steps, seen = [], {}
        for it in self.items:
            if it["action"] == "install":
                sd = os.path.join(self.stagedir, it["name"])
                cfg_old = self._cfg_old(it["name"])
                man = self.b.extract(it, it["path"], sd)
                it["manifest_info"] = man["info"]
                self.hookdirs[it["name"]] = (os.path.join(sd, "scripts"), list(man.get("scripts") or []))
                self.mans[it["name"]] = man
                new_rels = set()
                for e in man["files"]:
                    own = self.b.owner_of(e["rel"])
                    if own and own not in mine:
                        raise TxnError("E_CONFLICT", "file %s is owned by package %s" % (e["rel"], own))
                    fn = getattr(self.b, "path_owners", None)
                    for on, ok in (fn(e["rel"], mine) if fn else ()):
                        if (ok == "d") != (e["kind"] == "d"):  # dir vs non-dir clash
                            raise TxnError("E_CONFLICT", "%s is a %s of package %s but a %s here" % (
                                e["rel"], "directory" if ok == "d" else "file", on,
                                "directory" if e["kind"] == "d" else "file"))
                    prior = seen.get(e["rel"])
                    if prior and prior[0] != it["name"] and not (prior[1] == "d" and e["kind"] == "d"):
                        raise TxnError("E_CONFLICT", "%s provided by %s and %s" % (
                            e["rel"], prior[0], it["name"]))  # shared directories are fine
                    seen[e["rel"]] = (it["name"], e["kind"])
                    new_rels.add(e["rel"])
                    act = self._config_action(it["name"], e, cfg_old) if e.get("config") and e["kind"] == "f" else "place"
                    if act == "keep":
                        continue
                    if act == "replace":  # unmodified live config: keep a .axsave copy, then replace
                        steps.append({"op": "aside", "pkg": it["name"], "rel": e["rel"], "suffix": ".axsave"})
                        self.log.log("config.replace", pkg=it["name"], path=e["rel"])
                    suffix = ".axnew" if act == "axnew" else ""
                    if suffix:
                        self.log.log("config.axnew_written", pkg=it["name"], path=e["rel"])
                    steps.append({"op": "place", "pkg": it["name"], "rel": e["rel"], "entry": e, "sd": sd,
                                  "suffix": suffix})
                old = self.b.get(it["name"])
                if old:  # upgrade: files only in the old version go away
                    for rel, _h, _m in self.b.files(it["name"]):
                        if rel not in new_rels and not self._keep_config_on_remove(it["name"], rel, cfg_old) \
                                and not self._dir_shared(rel, mine):
                            steps.append({"op": "unplace", "pkg": it["name"], "rel": rel})
                if man.get("scripts"):
                    steps.append({"op": "hooks_put", "name": it["name"]})
                elif old:
                    steps.append({"op": "hooks_del", "name": it["name"]})
                steps.append({"op": "dbput", "name": it["name"], "files": man["files"], "item": it})
            elif it["action"] == "remove":
                if not self.b.get(it["name"]):
                    raise TxnError("E_RESOLVE", "package %s is not installed" % it["name"], reason="unsat")
                cfg_old = self._cfg_old(it["name"])
                for rel, _h, _m in self.b.files(it["name"]):
                    if not self._keep_config_on_remove(it["name"], rel, cfg_old) \
                            and not self._dir_shared(rel, mine):
                        steps.append({"op": "unplace", "pkg": it["name"], "rel": rel})
                steps.append({"op": "hooks_del", "name": it["name"]})
                steps.append({"op": "dbdel", "name": it["name"]})
        # unplace of directories must come after their children: deepest paths first
        steps.sort(key=lambda s: 0 if s["op"] != "unplace" else 1)
        unp = sorted([s for s in steps if s["op"] == "unplace"], key=lambda s: -s["rel"].count("/"))
        rest = [s for s in steps if s["op"] != "unplace"]
        places = [s for s in rest if s["op"] in ("place", "aside")]
        dbs = [s for s in rest if s["op"] not in ("place", "aside")]
        self.plan_steps = places + unp + dbs
        self.j["steps"] = [{"i": n, "op": s["op"], "rel": s.get("rel"), "name": s.get("name"), "suffix": s.get("suffix", ""),
                            "pkg": s.get("pkg"), "started": False, "done": False, "prev": None}
                           for n, s in enumerate(self.plan_steps)]
        self._save()

    def _snapshot(self):
        """Phase 5 (inside the lock, after verify): CONFIG-SNAPSHOTS.md 3 recovery snapshot."""
        self._phase("snapshot")
        sdir = os.path.join(self.p["snapshots"], self.txn)
        _guard(self.root, sdir, self.undo)
        os.makedirs(self.undo, mode=0o700, exist_ok=True)  # also creates sdir
        os.chmod(sdir, 0o700)
        if not self.snapshots_auto:
            self.log.log("snapshot.skip", level="warn", msg="snapshots.auto = false: no recovery snapshot")
            self.warnings.append("snapshots.auto = false: no recovery snapshot")
            return
        etc = os.path.join(self.root, "etc/ax")
        if os.path.isdir(etc) and not os.path.islink(etc):
            shutil.copytree(etc, os.path.join(sdir, "etc-ax"), symlinks=True)
        else:
            os.makedirs(os.path.join(sdir, "etc-ax"))
        pins = os.path.join(etc, "pins.conf")
        if os.path.isfile(pins) and not os.path.islink(pins):
            shutil.copy2(pins, os.path.join(sdir, "pins.conf"))
        else:
            open(os.path.join(sdir, "pins.conf"), "w").close()
        cfgn = 0
        for it in self.items:
            if it["action"] == "skip":
                continue
            for rel in sorted(self._cfg_old(it["name"])):
                src = os.path.join(self.root, rel)
                if os.path.isfile(src) and not os.path.islink(src) and os.path.realpath(src) == src:
                    dst = os.path.join(sdir, "config", it["name"], rel)
                    _guard(self.root, dst)
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    shutil.copy2(src, dst)
                    cfgn += 1
        inst = getattr(self.b, "installed", None)
        man = {"v": 1, "id": self.txn, "ts": axlog._now(), "op": self.op, "kind": "auto",
               "targets": self.targets, "ax_version": "phase1", "partial": False, "undo": "present",
               "config_files": cfgn,
               "packages": sorted(inst() if inst else [], key=lambda x: x["name"])}
        mp = os.path.join(sdir, "manifest.json")
        _write_json_atomic(self.root, mp, man)  # written last
        self.snap_hash = _manifest_hash(self.root, self.txn)
        self.j["snapshot"], self.j["manifest_sha256"] = self.txn, self.snap_hash
        self._save()
        self.log.log("snapshot.create", snapshot=self.txn, kind="auto", partial=False,
                     bytes=_tree_bytes(sdir), manifest_sha256=self.snap_hash)

    def _cfg_old(self, name):
        fn = getattr(self.b, "config_info", None)
        return fn(name) if fn else {}

    def _dir_shared(self, rel, mine):
        """A directory another installed package (not part of this transaction) also owns stays."""
        fn = getattr(self.b, "dir_shared", None)
        return bool(fn and fn(rel, mine))

    def _live(self, rel):
        fn = getattr(self.b, "live_sha256", None)
        return fn(rel) if fn else None

    def _config_action(self, name, e, cfg_old):
        """CONFIG-SNAPSHOTS.md 1.4 decision table, non-interactive (a conflict is `keep`)."""
        rel, p_new, live = e["rel"], e["sha256"], self._live(e["rel"])
        p_old = cfg_old.get(rel)
        if live is None:
            return "place" if p_old is None else "axnew"  # a deleted config is not recreated
        if live == p_new:
            return "keep"  # user already has this content (pristine advances with the db record)
        if p_old is None:
            return "axnew"  # unowned file in the way: conflict -> keep, shipped copy as .axnew
        if live == p_old:
            return "place" if p_new == p_old else "replace"
        return "keep" if p_new == p_old else "axnew"

    def _keep_config_on_remove(self, name, rel, cfg_old):
        if rel not in cfg_old:
            return False
        live = self._live(rel)
        if live is None or live == cfg_old[rel]:
            return False
        self.log.log("config.keep", pkg=name, path=rel, msg="modified config kept on removal")
        return True

    # ---- scripts (TRANSACTIONS.md Scripts): no chroot in phase 1, cwd=root, minimal env
    def _hooks_dir(self, name):
        return _hooks_dir(self.root, name)

    def _run_hook(self, it, hook, old_version=None, post=False):
        """Run one hook of package `it`; returns True if it ran ok (or does not exist)."""
        name = it["name"]
        if it["action"] == "install":
            d, have = self.hookdirs.get(name, (None, []))
        else:
            # remove: pre-remove runs from the installed copy; post-remove from the copy the
            # hooks_del step moved to undo/ (the installed copy is gone by then)
            d = os.path.join(self.undo, "hooks-" + name) if post else self._hooks_dir(name)
            have = os.listdir(d) if os.path.isdir(d) else []
        if hook not in have:
            return True
        path = os.path.join(d, hook)
        env = {"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "AX_ROOT": self.root, "AX_TXN": self.txn,
               "AX_PKG": name, "AX_VERSION": str(it.get("version") or "")}
        if old_version:
            env["AX_OLD_VERSION"] = str(old_version)
        t0 = time.time()
        rc, msg = None, None
        try:
            rc = subprocess.run([path], cwd=self.root, env=env, stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=self.script_timeout)
            out = rc.stdout.decode("utf-8", "replace")[-500:]
            rc, msg = rc.returncode, out
        except subprocess.TimeoutExpired:
            msg = "timeout after %ds" % self.script_timeout
        except OSError as e:
            msg = "cannot run: %s" % e
        ok = rc == 0
        self.log.log("script.run", level="info" if ok else "error", pkg=name, ver=it.get("version"),
                     script=hook, exit=rc, ok=ok, duration_ms=int((time.time() - t0) * 1000), msg=msg)
        if not ok:
            self._last_hook_err = "%s of %s failed (%s)" % (hook, name, "rc=%s" % rc if rc is not None else msg)
        return ok

    def _hook_for(self, it, phase):
        if it["action"] == "remove":
            return phase + "-remove", None
        old = self.olds.get(it["name"])  # version installed before this transaction
        return (phase + "-upgrade", old) if old else (phase + "-install", None)

    def _pre_scripts(self):
        for it in self.items:
            if it["action"] == "skip":
                continue
            hook, old = self._hook_for(it, "pre")
            if not self._run_hook(it, hook, old):
                e = TxnError("E_SCRIPT", self._last_hook_err)
                e.nothing_changed = True  # pre-* scripts run before the first commit step
                raise e

    def _post_scripts(self):
        for it in self.items:
            if it["action"] == "skip":
                continue
            hook, old = self._hook_for(it, "post")
            if not self._run_hook(it, hook, old, post=True):
                if self.strict:
                    raise TxnError("E_SCRIPT", self._last_hook_err)
                self.warnings.append(self._last_hook_err)

    def _commit(self):
        self._phase("commit")
        self.olds = {it["name"]: (self.b.get(it["name"]) or {}).get("version") for it in self.items}
        self._pre_scripts()
        for n, s in enumerate(self.plan_steps):
            self._inject("commit:%d" % n)
            js = self.j["steps"][n]
            # Rule: journal "started" (fsynced) BEFORE the side effect, "done" after. Rollback
            # undoes exactly the started steps, idempotently. For db steps the previous record
            # is captured in the same write as "started".
            if s["op"] in ("dbput", "dbdel"):
                js["prev"] = self.b.db_prev(s["name"])
            js["started"] = True
            self._save()
            if s["op"] == "place":
                if s.get("suffix"):
                    self.b.place(s["entry"], s["sd"], self.undo, suffix=s["suffix"])
                else:
                    self.b.place(s["entry"], s["sd"], self.undo)
            elif s["op"] == "aside":
                self.b.copy_aside(s["rel"], s["suffix"], self.undo)
            elif s["op"] == "unplace":
                self.b.unplace(s["rel"], self.undo)
            elif s["op"] == "hooks_put":
                _hooks_put(self.root, self.undo, s["name"], self.hookdirs[s["name"]][0])
            elif s["op"] == "hooks_del":
                _hooks_del(self.root, self.undo, s["name"])
            elif s["op"] == "dbput":
                self.b.db_put(s["name"], self.mans[s["name"]], s["item"], self.txn)
            else:
                self.b.db_delete(s["name"])
            js["done"] = True
            self._save()
        for it in self.items:
            if it["action"] == "install":
                self.log.log("pkg.install", pkg=it["name"], ver=it["version"], repo=it.get("repo"),
                             channel=it.get("channel"))
            elif it["action"] == "remove":
                self.log.log("pkg.remove", pkg=it["name"], ver=it.get("version"))
        self.j["committed"] = True
        self._save()
        self.log.commit(files=len([s for s in self.plan_steps if s["op"] in ("place", "unplace")]))

    def _post(self):
        self._phase("post")  # service restarts: later work (UPDATES.md)
        self._post_scripts()

    def _cleanup_staging(self):
        _rmtree(self.root, self.stagedir)

    def _end(self, result, error=None):
        """txn.end, with snapshot and snapshot_manifest_sha256 when this transaction made a snapshot
        (the manifest is not changed after creation in phase 1, so the hash is recomputed)."""
        extra = {}
        if self.snap_hash:
            extra = {"snapshot": self.txn, "snapshot_manifest_sha256": _manifest_hash(self.root, self.txn)}
        self.log.end(result, error=error, **extra)

    def _finish(self, result, error=None):
        self._phase_unlock_safe()
        self._cleanup_staging()
        self.j["state"], self.j["result"] = "done", result
        self._save()
        self._end(result, error=error)
        return Result(self.txn, result, error, steps=len(self.j.get("steps", [])), warnings=self.warnings)

    def _phase_unlock_safe(self):
        self.log.phase("unlock")
        self.j["phase"] = "unlock"

    def _fail(self, te):
        steps = self.j.get("steps", [])
        started = self.j.get("phase") in ("commit", "post") and not te.nothing_changed
        if not started:
            self._cleanup_staging()
            self.j["state"], self.j["result"] = "done", "failed"
            self._save()
            self._end("failed", error=te.obj())
            return Result(self.txn, "failed", te.obj())
        try:
            rollback(self.root, self.j, self.b, self.log, self.undo)
        except Exception as e:
            re_ = TxnError("E_ROLLBACK", "rollback failed; run ax recover", str(e))
            self.log.log("rollback.end", level="error", result="failed", error=re_.obj())
            self._end("failed", error=re_.obj())
            return Result(self.txn, "failed", re_.obj(), exit=None)
        self._cleanup_staging()
        self.j["state"], self.j["result"] = "done", "rolled_back"
        self._save()
        self._end("rolled_back", error=te.obj())
        return Result(self.txn, "rolled_back", te.obj())


def rollback(root, j, b, log, undo):
    """Undo journal steps in reverse. `owner` unused except for symmetry; steps need b only."""
    log.log("rollback.begin", reason=j.get("phase"))
    snap = j.get("manifest_sha256")
    if snap:
        h = _manifest_hash(root, j["txn"])
        ok = h == snap
        log.log("snapshot.restore", snapshot=j["txn"], reason="rollback", manifest_sha256=h, manifest_ok=ok)
        if not ok:  # non-interactive: refuse (LOGGING.md, TRANSACTIONS.md Snapshots integrity)
            raise TxnError("E_SNAPSHOT", "snapshot manifest hash does not match; rollback refused",
                           reason="manifest-hash")
    for s in reversed(j["steps"]):
        if not s.get("started"):
            continue  # never touched anything
        if s["op"] in ("place", "aside"):
            if s.get("suffix"):
                b.undo_place(s["rel"], undo, suffix=s["suffix"])
            else:
                b.undo_place(s["rel"], undo)
        elif s["op"] == "unplace":
            b.undo_unplace(s["rel"], undo)
        elif s["op"] in ("hooks_put", "hooks_del"):
            _hooks_undo(root, undo, s["name"])
        else:  # dbput / dbdel: back to the recorded previous record (or none)
            prev = s.get("prev")
            if prev:
                b.db_restore(s["name"], prev)
            else:
                b.db_delete(s["name"])
    log.log("rollback.end", result="ok")


def _sweep(b):
    """Remove leftover temp files of interrupted placements (axstage.sweep), only under the lock."""
    fn = getattr(b, "sweep", None)
    if fn:
        fn()


def recover(root, backend, log_path=None, _locked=False):
    """Crash recovery (TRANSACTIONS.md Crash recovery). Returns [(txn, result)]."""
    p = paths(root)
    out = []
    lock = None
    _guard(os.fspath(root), p["lock"], p["journal"], p["staging"], p["snapshots"])
    if not _locked:
        lock = _Lock(p["lock"])
        lock.take("recover")
    try:
        jd = p["journal"]
        _sweep(backend)
        names = sorted(n for n in os.listdir(jd) if n.endswith(".json")) if os.path.isdir(jd) else []
        for n in names:
            path = os.path.join(jd, n)
            _guard(os.fspath(root), path)
            with open(path) as f:
                j = json.load(f)
            if j.get("state") == "done":
                continue
            txn = j.get("txn")
            if not (isinstance(txn, str) and TXN_RE.match(txn) and n == txn + ".json"):
                raise TxnError("E_SANDBOX", "journal %s has an unsafe transaction id" % n)
            undo = os.path.join(p["snapshots"], txn, "undo")
            log = axlog.LogWriter(log_path or p["log"], txn=txn)
            try:
                if j.get("phase") == "commit" and not j.get("committed"):
                    rollback(os.fspath(root), j, backend, log, undo)
                    res = "rolled_back"
                elif j.get("committed"):
                    res = "ok"  # post steps are idempotent no-ops in phase 1
                else:
                    res = "aborted"
                _rmtree(os.fspath(root), os.path.join(p["staging"], txn))
                j["state"], j["result"] = "done", res
                _write_json_atomic(os.fspath(root), path, j)
                extra = {}
                if j.get("manifest_sha256"):
                    extra = {"snapshot": txn, "snapshot_manifest_sha256": _manifest_hash(root, txn)}
                log.end(res, recovered=True, **extra)
            finally:
                log.close()
            out.append((txn, res))
    finally:
        if lock:
            lock.release()
    return out


class DbAdapter(object):
    """Adapts axdb.Db (W03 facade: dict style, root-relative paths) to the db methods of the
    Backend contract. Rollback state uses entries(), which is lossless (dirs, links, config)."""

    def __init__(self, db):
        self.db = db
        self._dirs = None  # dir rel -> owners, rebuilt after any db write

    def owner_of(self, rel):
        return self.db.owner_of(rel)

    def get(self, name):
        return self.db.get(name)

    def files(self, name):
        return [(e["rel"], e["sha256"], e["mode"]) for e in self.db.entries(name)]

    def _paths(self):
        if self._dirs is None:
            self._dirs = {}
            for n in self.db.names():
                for e in self.db.entries(n):
                    self._dirs.setdefault(e["rel"], set()).add((n, e["kind"]))
        return self._dirs

    def path_owners(self, rel, excluding=()):
        """[(package, kind)] of installed packages (not in `excluding`) that list `rel`."""
        return sorted(x for x in self._paths().get(rel, ()) if x[0] not in set(excluding))

    def dir_shared(self, rel, excluding):
        """True when `rel` is a directory entry of an installed package not in `excluding`."""
        return any(k == "d" for _n, k in self.path_owners(rel, excluding))

    def installed(self):
        return [{"name": d["name"], "version": d["version"], "repo": d.get("repo") or "",
                 "channel": d.get("channel") or ""} for d in self.db.installed()]

    def config_info(self, name):
        """{rel: shipped sha256} of the config files of the installed version (the pristine)."""
        return dict((e["rel"], e["sha256"]) for e in self.db.entries(name) if e.get("config"))

    def db_prev(self, name):
        info = self.db.get(name)
        if info is None:
            return None
        return {"info": info, "entries": self.db.entries(name)}

    def db_put(self, name, manifest, item, txn):
        self._dirs = None
        self.db.put(name, manifest["info"], manifest["files"], reason=item.get("reason", "explicit"),
                    repo=item.get("repo"), channel=item.get("channel"), txn=txn,
                    installed=axlog._now()[:19] + "Z")

    def db_restore(self, name, prev):
        self._dirs = None
        info = prev["info"]
        self.db.put(name, info, prev["entries"], reason=info.get("reason"), repo=info.get("repo"),
                    channel=info.get("channel"), installed=info.get("installed") or "",
                    txn=info.get("txn") or "")

    def db_delete(self, name):
        self._dirs = None
        self.db.delete(name)


class StageAdapter(object):
    """Adapts axstage (W04) to the Backend contract. extract() returns {"info", "files"} with
    Entry dicts; place/unplace/undo_* rebuild Entry objects from those dicts."""

    def __init__(self, root, axstage_module=None):
        if axstage_module is None:
            import axstage as axstage_module
        self.root, self.m = root, axstage_module

    def sweep(self):
        return self.m.sweep(self.root)

    def extract(self, item, path, stagedir):
        man = self.m.extract(path, stagedir, root=self.root)
        return {"info": man.info, "files": [e.to_dict() for e in man.order()], "scripts": man.scripts}

    def place(self, entry, stagedir, undo_dir, suffix=""):
        return self.m.place(self.root, stagedir, self.m.Entry(**entry), undo_dir, suffix=suffix)

    def copy_aside(self, rel, suffix, undo_dir):
        return self.m.copy_aside(self.root, rel, suffix, undo_dir)

    def live_sha256(self, rel):
        """sha256 of the live regular file <root>/rel, None if missing; never follows symlinks."""
        import hashlib
        root = os.path.realpath(os.fspath(getattr(self.root, "path", self.root)))
        path = os.path.join(root, rel)
        if os.path.realpath(os.path.dirname(path)) != os.path.dirname(path):
            raise TxnError("E_SANDBOX", "symlink in path of %s" % rel)
        try:
            fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
        except FileNotFoundError:
            return None
        except OSError:
            return "unreadable"
        h = hashlib.sha256()
        with os.fdopen(fd, "rb") as f:
            for blk in iter(lambda: f.read(1 << 20), b""):
                h.update(blk)
        return h.hexdigest()

    def unplace(self, rel, undo_dir):
        return self.m.unplace(self.root, rel, undo_dir)

    def undo_place(self, rel, undo_dir, suffix=""):
        return self.m.undo_place(self.root, rel, undo_dir, suffix=suffix)

    def undo_unplace(self, rel, undo_dir):
        return self.m.undo_unplace(self.root, rel, undo_dir)
