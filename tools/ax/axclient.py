#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axclient: the `ax` command line (T039 phase 1). Python 3 stdlib only.

    axclient.py --root DIR CMD [options]        (--root or $AX_ROOT; no default)
    CMD: init | install PKG[=VER]... | remove PKG... | list [--available]
         | verify [PKG...] | upgrade [PKG...] | pin add|remove|list
    global flags (go BEFORE CMD; also accepted after it): --repo DIR|file://DIR
         --channel stable|dev  --arch A  --keyring DIR  --no-verify  --dry-run
         [extensions: --log FILE  --trust LEVEL  --allow-reserved-names]
    install/upgrade also take --ignore-pin NAME.

Contract: agents/L12/T039-PLAN.md (L12 rulings). The root is never the host
root; every path goes through axsandbox. Exit codes: 0 ok, 1 failure or
unresolvable (E_RESOLVE, E_CONFLICT, E_PIN, rollback), 2 usage error,
3 lock held (E_LOCK), 4 trust or verify failure (E_TRUST, E_VERIFY),
5 sandbox refusal (E_SANDBOX). A failure prints `E_CODE: message` on stderr;
the code is also in txn.end error.code of <root>/var/log/ax/ax.jsonl.

Structure. This file is glue. `ClientBackend` implements the duck-typed backend
that axtxn.Txn expects (see axtxn docstring) by delegating:
  sandbox     axsandbox.Sandbox            paths, init_root
  installed   axdb.Db(sandbox)             records
  verify      axverify.get_verifier()      fails closed by default (stub)
  plan        axlocalrepo + axresolve      index, pins, channels   [W07, landed?]
  stage       axstage.Stager(sandbox)      extract/place/unplace/undo_*   [W04, landed?]
A missing sibling module stops the command with E_INTERNAL and exit 2; the
client never does that module's job itself.

Names the client calls on modules that were not yet on a branch when this was
written (owners: please match or tell W06):
  axlocalrepo.load(repo_dir, channel) -> list of record dicts: name, version,
      arch, filename, size, sha256, repo, channel, depends, conflicts,
      provides, replaces (axresolve.load_index record shape)
  axstage.Stager(sandbox): .extract(item, archive_path, stagedir) -> manifest
      {"info": <record dict, see below>, "files": [entry dicts]}, .place(entry,
      stagedir, undo_dir), .unplace(rel, undo_dir), .undo_place(rel, undo_dir),
      .undo_unplace(rel, undo_dir). Entry: rel (absolute installed path as in
      AXFILES), kind f|d|l, mode, sha256, config (bool).
  manifest["info"] is a dict with keys name, version, arch, axinfo, axfiles,
      axconfig (the raw member texts); axdb.Record is built from it.
"""

import argparse
import datetime
import importlib
import os
import platform
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import axlog  # noqa: E402

EXIT_OK, EXIT_FAIL, EXIT_USAGE, EXIT_LOCK, EXIT_TRUST, EXIT_SANDBOX = 0, 1, 2, 3, 4, 5
EXIT_BY_CODE = {"E_LOCK": EXIT_LOCK, "E_VERIFY": EXIT_TRUST, "E_TRUST": EXIT_TRUST,
                "E_SANDBOX": EXIT_SANDBOX, "E_USAGE": EXIT_USAGE}


_CRED = re.compile(r"([^\s/:@]+):([^\s/@]+)@")


def redact(text):
    """Never let `user:secret@host` credentials reach an error message or the log."""
    return _CRED.sub(r"\1:***@", str(text))


class Fatal(Exception):
    def __init__(self, code, msg, exit_code=None):
        msg = redact(msg)
        Exception.__init__(self, msg)
        self.code = code
        self.exit_code = EXIT_BY_CODE.get(code, EXIT_FAIL) if exit_code is None else exit_code


def _mod(name):
    try:
        return importlib.import_module(name)
    except ImportError as e:
        raise Fatal("E_INTERNAL", "module %s is not available (%s)" % (name, e), EXIT_USAGE)


# ---------------------------------------------------------------- pins.conf

def parse_pins(path):
    """pins.conf: `name constraint [# reason]` per line (CONFIG-SNAPSHOTS.md 2.1)."""
    pins = {}
    if not os.path.isfile(path):
        return pins
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            parts = line.split(None, 1)
            if len(parts) != 2:
                raise Fatal("E_CONFIG", "%s:%d: want `name constraint`" % (path, n))
            pins.setdefault(parts[0], []).append(parts[1])
    return pins


def split_target(t):
    name, _, ver = t.partition("=")
    return name, ver


# ---------------------------------------------------------------- backend

class ClientBackend(object):
    """The backend axtxn.Txn drives. See axtxn docstring for the method contract."""

    def __init__(self, ctx, op):
        self.ctx, self.op = ctx, op
        self.a = ctx.a
        self.root = ctx.sandbox
        self.db = _mod("axdb").Db(self.root)  # dict facade, paths without leading slash
        self._stager = None
        self._dbad = None
        self._fetch_err = {}
        self.logw = None  # the transaction's log writer, set by _run_txn
        self.plan_items = []
        self._verifier = None
        self.avail = None

    # -- plan ------------------------------------------------------------
    def _txn_error(self, code, msg):
        return _mod("axtxn").TxnError(code, redact(msg))

    def _repo_verifier(self):
        """axverify.RepoVerifier for axlocalrepo. Default backend is the fail-closed stub;
        AX_VERIFY_BACKEND=openssl with AX_ALLOW_HOST_OPENSSL=1 is the test-only switch."""
        verify = _mod("axverify")
        a = self.a
        try:
            ring = _mod("axtrust").Keyring(self.ctx.keys)
            v = verify.get_verifier(keyring=ring)
            return verify.RepoVerifier(level=a.trust, verifier=v, keys=None, keyring=ring, no_verify=a.no_verify)
        except verify.VerifyError as e:
            raise self._txn_error("E_TRUST", str(e))

    def _load_repo(self):
        """Open every source of the chosen channel(s). --repo is the base directory
        <base>/<channel>/<repo>/<arch>/ (REPOSITORY.md 3). Returns the verified records."""
        if self.avail is not None:
            return self.avail
        lr = _mod("axlocalrepo")
        a = self.a
        if not a.repo:
            raise self._txn_error("E_RESOLVE", "no repository: pass --repo DIR")
        arch = a.arch or platform.machine() or "x86_64"
        verifier = self._repo_verifier()
        try:
            state = self.root.resolve("var/lib/ax/state")
        except _mod("axsandbox").SandboxError as e:
            raise self._txn_error("E_SANDBOX", str(e))
        avail, self.sources = [], {}
        try:
            layout = lr.list_layout(lr.repo_path(a.repo))
            for ch in (("stable", "dev") if a.channel == "dev" else ("stable",)):
                for repo, arches in sorted(layout.get(ch, {}).items()):
                    if arch not in arches:
                        continue
                    src = lr.open_source(lr.repo_path(a.repo), repo, channel=ch, arch=arch, state_dir=state,
                                         verifier=verifier, priority=100 if repo == "core" else 50)
                    self.sources[(repo, ch)] = src
                    avail.extend(src.packages())
        except lr.LocalRepoError as e:
            raise self._txn_error(e.code, str(e))
        for (rname, ch), src in sorted(self.sources.items()):
            ws = [redact(w) for w in getattr(src, "warnings", [])]
            for w in ws:
                sys.stderr.write("warning: %s\n" % w)
            if self.logw is not None:
                self.logw.log("repo.sync", level="warn" if ws else "info", repo=rname, channel=ch,
                              result="ok", warnings=ws)
        if not self.sources:
            raise self._txn_error("E_RESOLVE", "no %s repository for %s under %s" % (a.channel, arch, a.repo))
        self.avail = avail
        return avail

    def plan(self, op, targets):
        self.plan_items = self._plan(op, targets)
        return self.plan_items

    def _plan(self, op, targets):
        installed = {r["name"]: r for r in self.db.installed()}
        if op == "remove":
            items = []
            for n in targets:
                r = installed.get(n)
                if r is None:
                    raise self._txn_error("E_RESOLVE", "%s is not installed" % n)
                items.append(dict(name=n, version=r["version"], archive=None, sha256=None, repo=r.get("repo", ""),
                                  channel=r.get("channel", ""), reason=r.get("reason", "explicit"), action="remove"))
            return items
        resolve = _mod("axresolve")
        meta = _mod("axmeta")
        avail = self._load_repo()
        pins = parse_pins(self.root.resolve("etc/ax/pins.conf"))
        channels = ("stable", "dev") if self.a.channel == "dev" else ("stable",)
        wanted = {}
        for t in targets:
            n, v = split_target(t)
            wanted[n] = v
        items, requests = [], []
        for n, v in wanted.items():
            cur = installed.get(n)
            if cur is not None and not v:
                # installed, no explicit version: take a newer allowed version if there is one
                # (contract: install of a newer version upgrades), else a no-op. Never a
                # downgrade or channel switch; an explicit name=VER is the only way to those.
                requests.append("%s >> %s" % (n, cur["version"]))
            else:
                requests.append("%s = %s" % (n, v) if v else n)
        if op == "remove":
            return items
        def run_resolve(reqs):
            try:
                return resolve.resolve(reqs, avail, installed=list(installed.values()), pins=pins,
                                       channels=channels, ignore_pins=self.a.ignore_pin, arch=self.a.arch)
            except resolve.ResolveError as e:
                raise self._txn_error(getattr(e, "code", "E_RESOLVE"), str(e))

        plans = []
        upg = [r for r in requests if " >> " in r and r.split()[0] in installed and not wanted.get(r.split()[0])]
        requests = [r for r in requests if r not in upg]
        if upg:
            # one resolve per package: "nothing newer is allowed" (none exists, or a pin or the
            # channel forbids it) must not block the other packages.
            for r in upg:
                try:
                    plans.append(run_resolve([r]))
                except _mod("axtxn").TxnError as e:
                    if e.code not in ("E_RESOLVE", "E_PIN"):
                        raise
                    why = "held by pin" if e.code == "E_PIN" else "up to date"
                    nm = r.split()[0]
                    if e.code == "E_PIN":
                        print("held by pin %s" % nm)
                    elif op == "upgrade":
                        print("%s: up to date" % nm)
                    else:
                        print("%s: already installed (%s), nothing newer allowed" % (nm, installed[nm]["version"]))
                    n = r.split()[0]
                    cur = installed[n]
                    items.append(dict(name=n, version=cur["version"], archive=None, sha256=None, repo=cur.get("repo", ""),
                                      channel=cur.get("channel", ""), reason=why, action="skip"))
        if requests:
            plans.append(run_resolve(requests))
        for plan in plans:
            for rec in list(plan.install) + list(getattr(plan, "upgrade", [])):
                n = rec["name"]
                cur = installed.get(n)
                explicit = bool(wanted.get(n))
                if cur is not None and not explicit and meta.compare_versions(rec["version"], cur["version"]) <= 0:
                    items.append(dict(name=n, version=cur["version"], archive=None, sha256=None, repo=cur.get("repo", ""),
                                      channel=cur.get("channel", ""), reason="up to date", action="skip"))
                    continue
                items.append(dict(name=n, version=rec["version"], archive=None, record=rec,
                                  sha256=rec["sha256"], size=rec.get("size"), repo=rec.get("repo", ""),
                                  channel=rec.get("channel", ""), reason="explicit" if n in wanted else "dep",
                                  action="install", old=cur["version"] if cur else None,
                                  downgrade=bool(cur and meta.compare_versions(rec["version"], cur["version"]) < 0)))
            for rec in plan.remove:
                items.append(dict(name=rec["name"], version=rec["version"], archive=None, sha256=None,
                                  repo=rec.get("repo", ""), channel=rec.get("channel", ""), reason="replaced",
                                  action="remove"))
            for w in plan.warnings:
                sys.stderr.write("warning: %s\n" % w)
        return items

    # -- download and verify ----------------------------------------------
    def fetch(self, item):
        """Copy the archive into <root>/var/cache/ax/pkg. axlocalrepo verifies the copy against
        the verified index (sha256, size, signature per the verifier). A verification failure is
        remembered and reported by verify(), so axtxn logs pkg.verify ok=false with the reason."""
        lr = _mod("axlocalrepo")
        rec = item["record"]
        src = self.sources.get((rec.get("repo", ""), rec.get("channel", "")))
        if src is None:
            raise self._txn_error("E_INTERNAL", "no source for %s" % item["name"])
        dest = self.root.resolve("var/cache/ax/pkg")
        try:
            return src.fetch(rec, dest)
        except lr.LocalRepoError as e:
            if e.code in ("E_VERIFY", "E_TRUST"):
                self._fetch_err[item["name"]] = (e.code, redact(e))
                return os.path.join(dest, "(rejected)")
            raise self._txn_error("E_NETWORK" if e.code == "E_PATH" else e.code, str(e))

    def verify(self, item, path):
        """-> (ok, code, msg, trust). The sha256 and size of the verified index are checked
        again here, also with --no-verify (TRUST.md 4.1). The signature was checked by
        axlocalrepo.fetch through the verifier chosen in _repo_verifier."""
        trust = _mod("axtrust")
        a = self.a
        label = "none" if a.no_verify else a.trust
        if item["name"] in self._fetch_err:
            code, msg = self._fetch_err[item["name"]]
            return False, code, msg, label
        try:
            if item.get("size") is not None and os.path.getsize(path) != int(item["size"]):
                return False, "E_VERIFY", "%s: size differs from the index" % os.path.basename(path), label
            if trust.sha256_file(path) != item["sha256"]:
                return False, "E_VERIFY", "%s: sha256 differs from the index" % os.path.basename(path), label
        except OSError as e:
            return False, "E_VERIFY", str(e), label
        return True, None, "ok", label

    # -- staging and database: axtxn's ready-made adapters over axstage and axdb ----------
    @property
    def stage(self):
        if self._stager is None:
            self._stager = _mod("axtxn").StageAdapter(self.root)
        return self._stager

    @property
    def dbad(self):
        if self._dbad is None:
            self._dbad = _mod("axtxn").DbAdapter(self.db)
        return self._dbad

    def sweep(self):
        return self.stage.sweep()

    def extract(self, item, path, stagedir):
        return self.stage.extract(item, path, stagedir)

    def _entry(self, d):
        return d

    # Everything below is delegated: config handling (CONFIG-SNAPSHOTS 1.4, .axnew/.axsave, keep
    # on remove) lives in axtxn, staging in axstage, records in axdb. One implementation.
    _STAGE = ("place", "copy_aside", "live_sha256", "unplace", "undo_place", "undo_unplace")
    _DB = ("owner_of", "get", "files", "config_info", "dir_shared", "db_prev", "db_put", "db_restore", "db_delete")

    def __getattr__(self, name):
        if name in ClientBackend._STAGE:
            return getattr(self.stage, name)
        if name in ClientBackend._DB:
            return getattr(self.dbad, name)
        raise AttributeError(name)


# ---------------------------------------------------------------- CLI

def _add_global(p, suppress):
    """Global flags go BEFORE the command (contract); sub-commands also accept them after it,
    with SUPPRESS so a value given before the command is kept."""
    d = (lambda v: argparse.SUPPRESS) if suppress else (lambda v: v)
    p.add_argument("--repo", default=d(None), help="local repository: DIR or file://DIR")
    p.add_argument("--channel", choices=("stable", "dev"), default=d("stable"))
    p.add_argument("--arch", default=d(None), help="architecture filter (default: any)")
    p.add_argument("--keyring", default=d(None), help="trusted keys directory (default <root>/etc/ax/keys)")
    p.add_argument("--log", default=d(None), help="JSONL log file (default <root>/var/log/ax/ax.jsonl, or $AX_LOG)")
    p.add_argument("--trust", choices=("strict", "signed", "hash-only"), default=d("signed"))
    p.add_argument("--no-verify", action="store_true", default=d(False), help="DEV ONLY: skip signature checks (loud, logged)")
    p.add_argument("--allow-reserved-names", action="store_true", default=d(False), help="DEV ONLY: allow reserved package names (loud, logged)")
    p.add_argument("--dry-run", action="store_true", default=d(False), help="show the plan, change nothing")


def build_parser():
    p = argparse.ArgumentParser(prog="ax", description="Axiovarn package manager (phase 1, local repos)")
    p.add_argument("--root", default=os.environ.get("AX_ROOT"), help="rootfs directory made by `ax init` (or $AX_ROOT); never the host root")
    _add_global(p, False)
    sub = p.add_subparsers(dest="cmd", required=True, metavar="CMD")

    def cmd(name, **kw):
        s = sub.add_parser(name, **kw)
        _add_global(s, True)
        return s
    cmd("init", help="create the rootfs marker and directories")
    s = cmd("install")
    s.add_argument("targets", nargs="+")
    s.add_argument("--ignore-pin", action="append", default=[], metavar="NAME", help="ignore pins on NAME for this run")
    s = cmd("remove")
    s.add_argument("targets", nargs="+")
    s = cmd("upgrade", help="install newer versions of installed packages")
    s.add_argument("targets", nargs="*")
    s.add_argument("--ignore-pin", action="append", default=[], metavar="NAME")
    s = cmd("list", help="list installed packages: NAME VERSION [CHANNEL]")
    s.add_argument("--available", action="store_true", help="list what the repository offers")
    s = cmd("verify", help="check installed files against the database")
    s.add_argument("targets", nargs="*")
    s = cmd("pin", help="manage <root>/etc/ax/pins.conf")
    s.add_argument("action", choices=("add", "remove", "list"))
    s.add_argument("name", nargs="?")
    s.add_argument("constraint", nargs="?", help="hold, '>= 1.2, << 2', repo=core, channel=stable")
    return p


class Ctx(object):
    def __init__(self, a):
        self.a = a
        if not a.root:
            raise Fatal("E_USAGE", "--root DIR (or AX_ROOT) is required", EXIT_USAGE)
        self.axsandbox = _mod("axsandbox")
        if a.repo and _CRED.search(a.repo):
            raise Fatal("E_CONFIG", "--repo must not contain credentials (user:password@); "
                        "local repositories need none", EXIT_USAGE)
        if a.repo and a.repo.startswith("file://"):
            a.repo = a.repo[len("file://"):]
        self.keys = a.keyring or os.path.join(os.path.abspath(a.root), "etc", "ax", "keys")
        self._sandbox = None
        self._log_path = None

    STATE_PATHS = ("var/lib/ax", "var/lib/ax/lock", "var/lib/ax/journal", "var/lib/ax/staging",
                   "var/lib/ax/snapshots", "var/lib/ax/state", "var/lib/ax/db", "var/cache/ax/pkg",
                   "var/log/ax", "var/log/ax/ax.jsonl", "etc/ax")

    def preflight(self):
        """Every state path through the sandbox BEFORE any command touches the root, read-only
        commands included (fail closed): a symlink out of the root is E_SANDBOX, exit 5.
        axtxn builds its state paths with plain joins, so this check is what keeps its lock and
        journal inside the root. A swap after the check is the documented TOCTOU limit."""
        try:
            for rel in self.STATE_PATHS:
                self.sandbox.resolve(rel)
        except self.axsandbox.SandboxError as e:
            raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)
        self._preflight_payload()

    def _preflight_payload(self):
        """The directories that installed packages live in are checked too: a payload directory
        replaced by a symlink out of the root is a sandbox refusal for every command."""
        try:
            axdb = importlib.import_module("axdb")
            db = axdb.Db(self.sandbox)
            seen = set()
            for name in db.names():
                for rel, _sha, _mode in db.files(name):
                    d = os.path.dirname(rel)
                    while d and d not in seen:
                        seen.add(d)
                        self.sandbox.resolve(d)
                        d = os.path.dirname(d)
        except ImportError:
            return
        except self.axsandbox.SandboxError as e:
            raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)

    @property
    def sandbox(self):
        if self._sandbox is None:
            try:
                self._sandbox = self.axsandbox.Sandbox(self.a.root)
            except self.axsandbox.SandboxError as e:
                raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)
        return self._sandbox

    @property
    def log_path(self):
        """<root>/var/log/ax/ax.jsonl through the sandbox (symlinks out of the root are refused).
        --log elsewhere is a visible, explicit override: warned on stderr and recorded as a
        log.override event in the default log. $AX_LOG is honoured only with
        AX_ALLOW_TEST_HOOKS=1 and then counts as the same kind of override."""
        if self._log_path is not None:
            return self._log_path
        try:
            default = self.sandbox.resolve("var/log/ax/ax.jsonl")
        except self.axsandbox.SandboxError as e:
            raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)
        explicit, src = self.a.log, "--log"
        env = os.environ.get("AX_LOG")
        if not explicit and env:
            if os.environ.get("AX_ALLOW_TEST_HOOKS") == "1":
                explicit, src = env, "AX_LOG"
            else:
                sys.stderr.write("note: $AX_LOG is ignored (set AX_ALLOW_TEST_HOOKS=1 for tests); logging to the root\n")
        if not explicit:
            self._log_path = default
            return default
        inside = None
        try:
            inside = self.sandbox.resolve(explicit) if not os.path.isabs(explicit) or \
                os.path.abspath(explicit).startswith(self.sandbox.path.rstrip("/") + "/") else None
        except self.axsandbox.SandboxError:
            inside = None
        if inside is not None:
            self._log_path = inside
            return inside
        target = os.path.abspath(explicit)
        sys.stderr.write("WARNING: %s sends the log to %s, outside the root %s (explicit override)\n"
                         % (src, redact(target), self.sandbox.path))
        w = axlog.LogWriter(default)
        try:
            w.log("log.override", level="warn", source=src, path=redact(target))
        finally:
            w.close()
        self._log_path = target
        return target


def _announce_overrides(ctx, targets):
    """Dev-only flags are loud on stderr and logged as trust.override (LOGGING.md)."""
    a = ctx.a
    if not (a.no_verify or a.allow_reserved_names):
        return
    logw = axlog.LogWriter(ctx.log_path)
    try:
        if a.no_verify:
            sys.stderr.write("WARNING: --no-verify: signatures are NOT checked (sha256 and size still are). Development use only.\n")
            logw.log("trust.override", level="warn", repo=a.repo or "", flag="--no-verify",
                     reason="verification-disabled", level_overridden=a.trust)
        if a.allow_reserved_names:
            sys.stderr.write("WARNING: --allow-reserved-names: reserved package names are allowed for this run. Development use only.\n")
            for t in targets:
                logw.log("trust.override", level="warn", repo=a.repo or "", flag="--allow-reserved-names",
                         reason="reserved-prefix", pkg=split_target(t)[0])
    finally:
        logw.close()


def cmd_init(ctx):
    try:
        ctx.axsandbox.init_root(ctx.a.root)
    except ctx.axsandbox.SandboxError as e:
        raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)
    print("initialised %s" % ctx.sandbox.path)
    return EXIT_OK


def cmd_list(ctx):
    a = ctx.a
    if a.available:
        if not a.repo:
            raise Fatal("E_USAGE", "list --available needs --repo", EXIT_USAGE)
        be = ClientBackend(ctx, "list")
        try:
            recs = be._load_repo()
        except _mod("axtxn").TxnError as e:
            raise Fatal(e.code, e.msg, None)
        for r in sorted(recs, key=lambda r: (r["name"], r["version"])):
            print("%s %s %s" % (r["name"], r["version"], r.get("channel", "")) if r.get("channel") else "%s %s" % (r["name"], r["version"]))
        return EXIT_OK
    db = _mod("axdb").Db(ctx.sandbox)
    for r in sorted(db.installed(), key=lambda r: r["name"]):
        ch = r.get("channel")
        print("%s %s %s" % (r["name"], r["version"], ch) if ch else "%s %s" % (r["name"], r["version"]))
    return EXIT_OK


def cmd_verify(ctx):
    import hashlib
    import stat
    stage = _mod("axstage")
    sb = ctx.sandbox
    db = _mod("axdb").Db(sb)
    have = set(db.names())
    names = ctx.a.targets or sorted(have)
    bad = 0
    for n in names:
        if n not in have:
            print("MISSING-PACKAGE %s" % n)
            bad += 1
            continue
        cfg = {e["rel"] for e in db.entries(n) if e.get("config")}
        for rel, want, _mode in db.files(n):
            try:
                # lstat_in_root: a symlink anywhere in the parent path is E_PATH (exit 5), not "missing"
                st = stage.lstat_in_root(sb, rel)
                good = st is not None and stat.S_ISREG(st.st_mode)
                if good:
                    h = hashlib.sha256()
                    fd = os.open(sb.resolve(rel), os.O_RDONLY | os.O_NOFOLLOW)
                    with os.fdopen(fd, "rb") as f:
                        for blk in iter(lambda: f.read(1 << 20), b""):
                            h.update(blk)
                    good = h.hexdigest() == want
            except stage.StageError as e:
                if e.code == "E_PATH":
                    raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)
                good = False
            except ctx.axsandbox.SandboxError as e:
                raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)
            except OSError:
                good = False
            if not good and rel in cfg:
                # an owner-edited config file is not damage (docs/PHILOSOPHY.md)
                print("MODIFIED-CONFIG %s" % rel)
                continue
            print("%s %s" % ("ok" if good else "MISMATCH", rel))
            bad += 0 if good else 1
    if bad:
        sys.stderr.write("E_VERIFY: %d problem(s): installed files differ from the database (see MISMATCH lines)\n" % bad)
    return EXIT_FAIL if bad else EXIT_OK


def _symlink_in(ctx, msg):
    """True when a path named in msg has a symlink component inside the root."""
    root = ctx.sandbox.path.rstrip("/")
    for m in re.finditer(r"(/[^\s:'\"]+)", str(msg)):
        cur = root
        for part in [x for x in m.group(1).split("/") if x]:
            cur = os.path.join(cur, part)
            if os.path.islink(cur):
                return True
    return False


def _exit_for(ctx, res):
    """E_PATH is a sandbox refusal (exit 5); so is E_PLACE when the obstacle is a symlink
    (L12 ruling). An ordinary E_PLACE (a file in the way) stays exit 1."""
    msg = (res.error or {}).get("msg", "")
    if res.code == "E_PATH" or (res.code == "E_PLACE" and _symlink_in(ctx, msg)):
        return EXIT_SANDBOX
    return res.exit


def _run_txn(ctx, op, targets):
    txn = _mod("axtxn")
    a = ctx.a
    _announce_overrides(ctx, targets)
    backend = ClientBackend(ctx, op)
    t = txn.Txn(ctx.sandbox.path, op, list(targets), backend, log_path=ctx.log_path, yes=True,
                dry_run=a.dry_run)
    backend.logw = t.log
    res = t.run()
    for it in backend.plan_items:
        if it["action"] == "remove":
            print("would remove %s" % it["name"] if a.dry_run else "removed %s" % it["name"])
        elif it["action"] == "install":
            old = it.get("old")
            if it.get("downgrade"):
                print("%s downgrade %s %s -> %s" % ("would" if a.dry_run else "did", it["name"], old, it["version"]))
            elif old:
                print("would upgrade %s %s -> %s" % (it["name"], old, it["version"]) if a.dry_run
                      else "upgraded %s %s -> %s" % (it["name"], old, it["version"]))
            else:
                print("would install %s %s" % (it["name"], it["version"]) if a.dry_run
                      else "installed %s %s" % (it["name"], it["version"]))
    for w in res.warnings:  # failed post-* scripts: the commit stays, the owner is told
        sys.stderr.write("warning: %s\n" % redact(w))
    if res.error:
        raise Fatal(res.code, res.error.get("msg", ""), _exit_for(ctx, res))
    return res


def cmd_install(ctx, upgrade=False):
    a = ctx.a
    op = "upgrade" if upgrade else "install"
    res = _run_txn(ctx, op, a.targets)
    print("%s: %s%s" % (op, res.result, " (dry run)" if a.dry_run else ""))
    return res.exit


def cmd_upgrade(ctx):
    """Upgrade = install newer versions of installed packages."""
    db = _mod("axdb").Db(ctx.sandbox)
    have = db.names()
    targets = ctx.a.targets or have
    for n in targets:
        if n not in have:
            raise Fatal("E_RESOLVE", "%s is not installed" % n)
    ctx.a.targets = targets
    if not targets:
        print("nothing installed")
        return EXIT_OK
    return cmd_install(ctx, upgrade=True)


def cmd_remove(ctx):
    res = _run_txn(ctx, "remove", ctx.a.targets)
    print("remove: %s%s" % (res.result, " (dry run)" if ctx.a.dry_run else ""))
    return res.exit


def cmd_pin(ctx):
    a = ctx.a
    path = ctx.sandbox.resolve("etc/ax/pins.conf")
    lines = []
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            lines = f.read().splitlines()
    if a.action == "list":
        for k, v in sorted(parse_pins(path).items()):
            for c in v:
                print("%s %s" % (k, c))
        return EXIT_OK
    if not a.name:
        raise Fatal("E_USAGE", "pin %s needs a package name" % a.action, EXIT_USAGE)
    if a.action == "add":
        if not a.constraint:
            raise Fatal("E_USAGE", "pin add needs a constraint", EXIT_USAGE)
        resolve = _mod("axresolve")
        try:
            resolve.parse_pin(a.constraint)  # syntax check: a bare < or > is E_CONFIG
        except resolve.ResolveError as e:
            raise Fatal(getattr(e, "code", "E_CONFIG"), str(e))
        lines.append("%s %s" % (a.name, a.constraint))
    else:
        keep = [l for l in lines if l.split("#", 1)[0].split()[:1] != [a.name]]
        if len(keep) == len(lines):
            raise Fatal("E_RESOLVE", "no pin for %s" % a.name)
        lines = keep
    sb = ctx.sandbox
    try:
        sb.makedirs("etc/ax")
        with sb.open_write_atomic("etc/ax/pins.conf") as f:
            f.write(("\n".join(lines) + ("\n" if lines else "")).encode("utf-8"))
    except ctx.axsandbox.SandboxError as e:
        raise Fatal("E_SANDBOX", str(e), EXIT_SANDBOX)
    return EXIT_OK


COMMANDS = {"init": cmd_init, "install": cmd_install, "remove": cmd_remove, "list": cmd_list,
            "verify": cmd_verify, "pin": cmd_pin, "upgrade": cmd_upgrade}


def main(argv=None):
    try:
        a = build_parser().parse_args(argv)
    except SystemExit as e:
        return EXIT_USAGE if e.code else EXIT_OK
    try:
        ctx = Ctx(a)
        if a.cmd != "init":
            ctx.preflight()
        return COMMANDS[a.cmd](ctx)
    except Fatal as e:
        sys.stderr.write("%s: %s\n" % (e.code, e))
        return e.exit_code
    except Exception as e:  # a bug below the client must not print a traceback with paths
        code = getattr(e, "code", None)
        code = code if isinstance(code, str) and code.startswith("E_") else "E_INTERNAL"
        if type(e).__name__ == "SandboxError":  # any sandbox refusal is exit 5, wherever it surfaced
            code = "E_SANDBOX"
        sys.stderr.write("%s: %s: %s\n" % (code, type(e).__name__, redact(e)))
        return EXIT_BY_CODE.get(code, EXIT_FAIL)


if __name__ == "__main__":
    sys.exit(main())
