#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axlocalrepo: reader for a local file-directory ax repository (T039, W07).

Follows docs/ax/REPOSITORY.md (layout section 3, INDEX.meta section 6, REVOKED
section 6a, channels section 8, client steps section 11) and TRUST.md 5 and 6.
Python 3 stdlib plus axmeta.py, axrepo.py and axtrust.py from this directory.

Layout read:  <base>/<channel>/<repo>/<arch>/{INDEX,INDEX.sig,INDEX.meta,
              INDEX.meta.sig,REVOKED,REVOKED.sig,<name>-<ver>-<arch>.axpkg[.sig]}

What `LocalRepo.refresh()` does, in this order, and stops at the first failure
(it never falls back to a weaker policy):
  1. INDEX.meta: size limit, regular file (no symlink), parse, signature
     (unless the verifier is the explicit hash-only one).
  2. Serial must not be lower than the stored one (rollback/freeze), Expires is
     checked against on_expired (warn or fail).
  3. INDEX: must hash and size to INDEX-SHA256 / INDEX-Size of the verified
     meta, then its own signature; header Repo, Channel, Arch must match the
     directory it was read from; every Filename must follow the naming rules.
  4. REVOKED: required when INDEX.meta says Revoked-Serial is higher than the
     stored one, and a stored list may not disappear. It is verified, parsed
     and must not lower the stored revocation serial.
  5. Only after all of that, the stored serials are advanced (atomically).

Signature checking goes through axverify.RepoVerifier (W02); the default is
its fail-closed stub backend. All files are copied to a private directory
first and verified and parsed from the copy, so nothing can change between
the check and the use. No key is generated or shipped here.

Verifier: an axverify.RepoVerifier (W02), default RepoVerifier() = fail-closed stub.
refresh() runs axverify.verify_index with its level, backend, keys and keyring
(meta and index signatures, INDEX-SHA256 binding, serial, expiry); fetch() takes
hash and size only from the accepted IndexResult (package_entry). Refusals keep
their E_TRUST or E_VERIFY code.

Python API: LocalRepo, open_source, list_layout,
default_verifier, LocalRepoError.
"""
import hashlib
import os
import re
import shutil
import stat
import sys
import tempfile
import time

CHANNELS = ("stable", "dev")
NAME_RE = re.compile(r"^[a-z0-9][a-z0-9._+-]*$")
ARCH_RE = re.compile(r"^[a-z0-9_]+$")
FILE_RE = re.compile(r"^[a-z0-9][a-z0-9._+-]*$")
MAX_META = 64 * 1024
MAX_INDEX = 64 * 1024 * 1024
MAX_REVOKED = 1024 * 1024
MAX_SIG = 8 * 1024
MAX_ARCHIVE = 8 * 1024 * 1024 * 1024
INDEX_FORMAT_MAJOR = 1


class LocalRepoError(Exception):
    """Any refusal. `code` is one of E_PATH, E_FORMAT, E_TRUST, E_VERIFY, E_STATE.
    A serial rollback or freeze is E_TRUST (TRUST.md 5, LOGGING.md)."""

    def __init__(self, msg, code="E_VERIFY"):
        Exception.__init__(self, msg)
        self.code = code


def _err(msg, code="E_VERIFY"):
    return LocalRepoError(msg, code)


# ---------- lazy imports of the sibling tools ----------
def _tool(name):
    here = os.path.dirname(os.path.abspath(__file__))
    sys.path.insert(0, here)
    try:
        return __import__(name)
    except ImportError as ex:
        raise _err("%s.py is required next to axlocalrepo.py: %s" % (name, ex), "E_FORMAT")
    finally:
        sys.path.pop(0)


# ---------- client contract helpers (agents/L12/T039-PLAN.md) ----------
def repo_path(spec):
    """`--repo DIR` or `--repo file://DIR` to a directory path. Other schemes are refused."""
    if spec.startswith("file://"):
        spec = spec[len("file://"):]
        if not spec.startswith("/"):
            raise _err("file:// needs an absolute path", "E_PATH")
    elif "://" in spec:
        raise _err("only local directories and file:// are supported here", "E_PATH")
    return os.path.abspath(spec)


def default_state_dir(root):
    """Where the highest serials live inside an ax root (DESIGN.md paths)."""
    return os.path.join(root, "var", "lib", "ax", "state")


EXIT = {"E_TRUST": 4, "E_VERIFY": 4, "E_PATH": 5, "E_FORMAT": 1, "E_STATE": 1}


def exit_code(ex):
    """Contract exit code for a LocalRepoError: 4 trust/verify, 5 sandbox/path, else 1."""
    return EXIT.get(getattr(ex, "code", ""), 1)


# ---------- verifier: axverify.RepoVerifier (W02) ----------
def default_verifier():
    """axverify.RepoVerifier() at level signed with the fail-closed stub backend:
    it refuses every signature until a real backend is passed in."""
    return _tool("axverify").RepoVerifier()


# ---------- safe file access ----------
def _check_name(s, what, rx=NAME_RE):
    if not isinstance(s, str) or not rx.match(s) or ".." in s:
        raise _err("bad %s %r" % (what, s), "E_PATH")
    return s


def _read_regular(path, limit, what):
    """Read a regular file that is not a symlink, at most `limit` bytes."""
    try:
        st = os.lstat(path)
    except FileNotFoundError:
        raise _err("%s is missing" % what, "E_FORMAT")
    except OSError as ex:
        raise _err("%s: %s" % (what, ex), "E_FORMAT")
    if not stat.S_ISREG(st.st_mode):
        raise _err("%s is not a regular file (symlinks and special files are refused)" % what, "E_PATH")
    if st.st_size > limit:
        raise _err("%s is too large (%d > %d bytes)" % (what, st.st_size, limit), "E_FORMAT")
    flags = os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0)
    try:
        fd = os.open(path, flags)
    except OSError as ex:
        raise _err("%s: %s" % (what, ex), "E_PATH")
    with os.fdopen(fd, "rb") as f:
        data = f.read(limit + 1)
    if len(data) > limit:
        raise _err("%s is too large" % what, "E_FORMAT")
    return data


def _exists_regular(path):
    try:
        return stat.S_ISREG(os.lstat(path).st_mode)
    except OSError:
        return False


def _write_atomic(path, data):
    d = os.path.dirname(path)
    os.makedirs(d, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=".tmp-", dir=d)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise


def _sha256(data):
    return hashlib.sha256(data).hexdigest()


# ---------- layout discovery ----------
def list_layout(base):
    """What a base directory offers: {channel: {repo: [arch, ...]}}.
    Only names that follow the naming rules, only real directories (no
    symlinks). Advisory, like repos.txt: never a security decision."""
    out = {}
    base = os.path.abspath(base)
    for ch in CHANNELS:
        cd = os.path.join(base, ch)
        if not _isdir(cd):
            continue
        repos = {}
        for r in sorted(os.listdir(cd)):
            rd = os.path.join(cd, r)
            if not NAME_RE.match(r) or not _isdir(rd):
                continue
            arches = sorted(a for a in os.listdir(rd)
                            if ARCH_RE.match(a) and _isdir(os.path.join(rd, a)))
            repos[r] = arches
        out[ch] = repos
    return out


def _isdir(p):
    try:
        return stat.S_ISDIR(os.lstat(p).st_mode)
    except OSError:
        return False


# ---------- state (highest serials seen) ----------
class _State(object):
    """<state_dir>/<repo>.<channel> holds `index_serial` and `revoked_serial`
    (REPOSITORY.md 9). Kept apart from caches. A deleted file means no rollback
    protection until the next successful refresh; a corrupt file is an error."""

    def __init__(self, state_dir, repo, channel, arch):
        self.dir = state_dir
        self.path = os.path.join(state_dir, "%s.%s.%s" % (repo, channel, arch))
        self.index_serial = None
        self.revoked_serial = None
        if not os.path.exists(self.path):
            return
        text = _read_regular(self.path, 4096, "state file").decode("utf-8", "replace")
        for line in text.splitlines():
            if not line.strip() or line.startswith("#"):
                continue
            k, sep, v = line.partition("=")
            k, v = k.strip(), v.strip()
            if not sep or k not in ("index_serial", "revoked_serial") or not v.isdigit():
                raise _err("corrupt state file %s" % self.path, "E_STATE")
            setattr(self, k, int(v))

    def save(self, index_serial, revoked_serial, allow_lower=False):
        if self.index_serial is not None and index_serial < self.index_serial and not allow_lower:
            raise _err("refusing to lower the stored index serial", "E_TRUST")
        if (self.revoked_serial is not None and
                (revoked_serial is None or revoked_serial < self.revoked_serial)):
            revoked_serial = self.revoked_serial
        lines = ["index_serial = %d" % index_serial]
        if revoked_serial is not None:
            lines.append("revoked_serial = %d" % revoked_serial)
        _write_atomic(self.path, ("\n".join(lines) + "\n").encode())
        self.index_serial, self.revoked_serial = index_serial, revoked_serial


# ---------- the reader ----------
class LocalRepo(object):
    """One source: <base>/<channel>/<repo>/<arch>/.

    state_dir is required (rollback protection needs it). `log`, if given, is
    called as log(event, **fields) for refresh, verify and fetch results.
    on_expired is "warn" (default, offline machines are never bricked) or "fail".
    allow_rollback is the owner's explicit override for a lower serial.
    """

    def __init__(self, base, repo, channel="stable", arch="x86_64", state_dir=None,
                 verifier=None, on_expired="warn", allow_rollback=False, priority=50,
                 now=None, log=None):
        if channel not in CHANNELS:
            raise _err("unknown channel %r (want %s)" % (channel, " or ".join(CHANNELS)), "E_PATH")
        if on_expired not in ("warn", "fail"):
            raise _err("on_expired must be warn or fail", "E_FORMAT")
        if not state_dir:
            raise _err("state_dir is required (rollback protection needs it)", "E_STATE")
        _check_name(repo, "repo name")
        _check_name(arch, "arch", ARCH_RE)
        self.repo, self.channel, self.arch = repo, channel, arch
        self.base = os.path.abspath(base)
        if not _isdir(self.base) and not os.path.isdir(self.base):
            raise _err("base %s is not a directory" % base, "E_PATH")
        self.dir = os.path.join(self.base, channel, repo, arch)
        self._contain(self.dir)
        if not _isdir(self.dir):
            raise _err("%s/%s/%s is not offered by this base" % (channel, repo, arch), "E_PATH")
        self.verifier = verifier if verifier is not None else default_verifier()
        self.on_expired, self.allow_rollback = on_expired, allow_rollback
        self.priority, self.now, self._log = priority, now, log
        self.state = _State(state_dir, repo, channel, arch)
        self.warnings = []
        self.meta = None
        self.index_result = None
        self.records = None
        self.revoked = None
        self._by_file = {}

    # -- helpers
    def _emit(self, event, **kw):
        if self._log:
            self._log(event, repo=self.repo, channel=self.channel, **kw)

    def _contain(self, path):
        """No path component below base may be a symlink, so nothing resolves outside."""
        cur = self.base
        rel = os.path.relpath(path, self.base)
        if rel.startswith(".."):
            raise _err("path escapes the repository base", "E_PATH")
        for part in rel.split(os.sep):
            cur = os.path.join(cur, part)
            try:
                if stat.S_ISLNK(os.lstat(cur).st_mode):
                    raise _err("symlink in repository path: %s" % os.path.relpath(cur, self.base),
                               "E_PATH")
            except FileNotFoundError:
                break

    def _p(self, name):
        return os.path.join(self.dir, name)

    def _verify(self, path, kind, **kw):
        try:
            return self.verifier.verify(path, kind, **kw)
        except LocalRepoError:
            raise
        except Exception as ex:  # any verifier failure is a refusal, never a pass
            code = getattr(ex, "code", None)
            msg = getattr(ex, "msg", None) or str(ex)
            raise _err("%s: %s" % (kind, msg), code if code in ("E_TRUST", "E_VERIFY") else "E_TRUST")

    # -- refresh
    def _stage(self, stage, name, limit, required=True):
        """Copy <dir>/<name> and its .sig into the private stage directory.
        Returns (staged path, bytes) or (None, None) when optional and absent."""
        src = self._p(name)
        if not required and not os.path.lexists(src):
            return None, None
        raw = _read_regular(src, limit, name)
        dst = os.path.join(stage, name)
        _write_atomic(dst, raw)
        if os.path.lexists(src + ".sig"):
            _write_atomic(dst + ".sig", _read_regular(src + ".sig", MAX_SIG, name + ".sig"))
        return dst, raw

    def refresh(self):
        """Verify and load the index. Returns the list of warnings (e.g. expired).
        Raises LocalRepoError (see its .code) on any failure; state is only advanced on success.
        Files are copied to a private directory and verified and parsed from the copies."""
        trust = _tool("axtrust")
        self.warnings = []
        os.makedirs(self.state.dir, exist_ok=True)
        stage = tempfile.mkdtemp(prefix=".stage-", dir=self.state.dir)
        try:
            return self._refresh(stage, trust)
        finally:
            shutil.rmtree(stage, ignore_errors=True)

    def _refresh(self, stage, trust):
        ax = _tool("axverify")
        rv = self.verifier
        for attr in ("level", "verifier", "keys", "keyring", "no_verify", "now"):
            if not hasattr(rv, attr):
                raise _err("verifier must be an axverify.RepoVerifier", "E_FORMAT")
        # 1. stage INDEX.meta and INDEX (+ .sig), then let axverify decide: meta and
        #    index signatures, INDEX-SHA256 binding, serial rollback and expiry
        mp, meta_raw = self._stage(stage, "INDEX.meta", MAX_META)
        ip, idx_raw = self._stage(stage, "INDEX", MAX_INDEX)
        res = ax.verify_index(ip, mp, level=rv.level, verifier=rv.verifier, keys=rv.keys,
                              stored_serial=self.state.index_serial, on_expired=self.on_expired,
                              allow_rollback=self.allow_rollback, no_verify=rv.no_verify,
                              now=self.now, keyring=rv.keyring)
        if not res.ok:
            code = res.code if res.code in ("E_TRUST", "E_VERIFY") else "E_VERIFY"
            if not getattr(rv.verifier, "is_real", False) and res.code == "E_VERIFY":
                code = "E_TRUST"  # fail-closed stub: policy failure, not a bad signature
            raise _err("index: %s" % res.reason, code)
        self.index_result = res
        meta = res.meta
        self.warnings += list(res.warnings)
        # 2. extra checks on the bytes axverify accepted (same staged files)
        if "INDEX-Size" in meta and meta["INDEX-Size"] != str(len(idx_raw)):
            raise _err("INDEX size does not match INDEX-Size in INDEX.meta", "E_VERIFY")
        records = self._parse_index(ip, idx_raw)
        # 4. REVOKED
        revoked = self._load_revoked(meta, trust, stage)
        # 5. commit state
        self.meta, self.records, self.revoked = meta, records, revoked
        self._by_file = {r["filename"]: r for r in records}
        self.state.save(int(meta["Serial"]),
                        revoked.serial if revoked is not None else self.state.revoked_serial,
                        allow_lower=self.allow_rollback)
        self._emit("repo.refresh", serial=int(meta["Serial"]), packages=len(records),
                   warnings=len(self.warnings))
        return list(self.warnings)

    def _parse_index(self, ip, raw):
        axrepo = _tool("axrepo")
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            raise _err("INDEX is not valid UTF-8", "E_FORMAT")
        meta_mod = _tool("axmeta")
        try:
            idx = meta_mod.parse_index(text)
        except ValueError as ex:
            raise _err("INDEX: %s" % ex, "E_FORMAT")
        h = idx.header
        fmt = h.get("Index-Format", "")
        if not fmt.isdigit() or int(fmt) > INDEX_FORMAT_MAJOR:
            raise _err("INDEX: unsupported Index-Format %r" % fmt, "E_FORMAT")
        for key, want in (("Repo", self.repo), ("Channel", self.channel), ("Arch", self.arch)):
            if h.get(key) != want:
                raise _err("INDEX header %s is %r but it was read from %s: "
                           "refusing a mislabelled index" % (key, h.get(key), want), "E_VERIFY")
        if "Packages" in h and h["Packages"] != str(len(idx.packages)):
            raise _err("INDEX header Packages does not match the stanza count", "E_FORMAT")
        # records for the resolver, using axrepo's own conversion on the same bytes
        try:
            tmp_records = _records_from_text(axrepo, raw, self.priority, os.path.dirname(ip))
        except Exception as ex:
            raise _err("INDEX: %s" % ex, "E_FORMAT")
        seen = set()
        for r in tmp_records:
            fn = r.get("filename", "")
            self._check_filename(fn)
            for k in ("sha256", "size"):
                if not r.get(k):
                    raise _err("INDEX: %s has no %s" % (fn, k), "E_FORMAT")
            if not re.fullmatch(r"[0-9a-f]{64}", r["sha256"]):
                raise _err("INDEX: %s has a bad SHA256" % fn, "E_FORMAT")
            key = (r.get("name"), r.get("arch"), r.get("version"))
            if key in seen:
                raise _err("INDEX: duplicate %s %s" % (key[0], key[2]), "E_FORMAT")
            seen.add(key)
            r["source"] = {"repo": self.repo, "channel": self.channel, "arch": self.arch}
        return tmp_records

    @staticmethod
    def _check_filename(fn):
        """Filename is relative to the index directory: `<file>` or `../any/<file>` only."""
        if fn.startswith("../any/"):
            fn = fn[len("../any/"):]
        if not fn.endswith(".axpkg") or not FILE_RE.match(fn) or ".." in fn or "/" in fn:
            raise _err("INDEX: unsafe Filename %r" % fn, "E_PATH")

    def _load_revoked(self, meta, trust, stage):
        need = trust.need_revoked_fetch(meta, self.state.revoked_serial)
        rp, raw = self._stage(stage, "REVOKED", MAX_REVOKED, required=False)
        if rp is None:
            if need:
                raise _err("INDEX.meta announces Revoked-Serial %s but REVOKED is missing" %
                           meta.get("Revoked-Serial"), "E_TRUST")
            if self.state.revoked_serial is not None:
                raise _err("a stored revocation list disappeared from the source", "E_TRUST")
            return None
        signer = self._verify(rp, "revoked")
        try:
            rv = trust.parse_revoked(raw)
        except trust.TrustError as ex:
            raise _err("REVOKED: %s" % ex, "E_TRUST")
        if self.state.revoked_serial is not None and rv.serial < self.state.revoked_serial:
            raise _err("REVOKED Serial %d is lower than the stored %d" %
                       (rv.serial, self.state.revoked_serial), "E_TRUST")
        if "Revoked-Serial" in meta and rv.serial < int(meta["Revoked-Serial"]):
            raise _err("REVOKED Serial %d is lower than Revoked-Serial %s in INDEX.meta" %
                       (rv.serial, meta["Revoked-Serial"]), "E_TRUST")
        role = getattr(self.verifier, "role", None)
        is_root = bool(signer) and role is not None and role(signer) == "root"
        if signer is None or not is_root:
            others = [k for k in rv.keyids() if k != signer]
            if others:
                raise _err("REVOKED signer %s is not a root key and may only revoke itself; "
                           "the list names %s" % ((signer or "none")[:16], others[0][:16]), "E_TRUST")
        return rv

    # -- queries
    def packages(self):
        """Verified candidate records (resolver format of axrepo.load_index plus
        `source`). refresh() must have succeeded first."""
        if self.records is None:
            raise _err("call refresh() first", "E_STATE")
        return [dict(r) for r in self.records]

    def revoked_keyids(self):
        """Key ids from the verified REVOKED list of this source (apply them to the
        keyring with axtrust.apply_revoked; this reader never edits keys)."""
        return list(self.revoked.keyids()) if self.revoked is not None else []

    def find(self, name, version=None):
        if self.records is None:
            raise _err("call refresh() first", "E_STATE")
        return [dict(r) for r in self.records
                if r.get("name") == name and (version is None or r.get("version") == version)]

    # -- archives
    def fetch(self, record, dest_dir):
        """Copy the archive of `record` into dest_dir, verify it, return its path.

        The copy is hashed while it is written, Size and SHA256 come from the
        verified index, and the package signature is checked on the copy (so a
        file swapped after the check cannot be installed). dest_dir is created if
        needed; a bad copy is deleted. Never executes or interprets the archive."""
        if self.records is None:
            raise _err("call refresh() first", "E_STATE")
        fn = record.get("filename", "")
        known = self._by_file.get(fn)
        if known is None:
            raise _err("%s is not in the verified index" % fn, "E_VERIFY")
        self._check_filename(fn)
        # hash and size can only come from the index axverify accepted
        try:
            want_sha, want_size = self.index_result.package_entry(fn)
        except Exception as ex:
            raise _err("%s: %s" % (fn, getattr(ex, "msg", ex)), "E_TRUST")
        if record.get("sha256") != want_sha:
            raise _err("%s: record does not match the verified index" % fn, "E_VERIFY")
        src = os.path.normpath(os.path.join(self.dir, fn))
        if os.path.dirname(src) not in (self.dir, os.path.join(self.base, self.channel, self.repo, "any")):
            raise _err("archive path leaves the source directory", "E_PATH")
        self._contain(src)
        size = want_size
        if size > MAX_ARCHIVE:
            raise _err("%s is larger than the archive limit" % fn, "E_FORMAT")
        base = os.path.basename(src)
        os.makedirs(dest_dir, exist_ok=True)
        dest = os.path.join(dest_dir, base)
        fd, tmp = tempfile.mkstemp(prefix=".tmp-", dir=dest_dir)
        sig_src, sig_tmp = src + ".sig", None
        try:
            h = hashlib.sha256()
            n = 0
            try:
                sfd = os.open(src, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0))
            except OSError as ex:
                raise _err("%s: %s" % (fn, ex), "E_PATH")
            with os.fdopen(sfd, "rb") as s, os.fdopen(fd, "wb") as o:
                if not stat.S_ISREG(os.fstat(s.fileno()).st_mode):
                    raise _err("%s is not a regular file" % fn, "E_PATH")
                while True:
                    chunk = s.read(1 << 20)
                    if not chunk:
                        break
                    n += len(chunk)
                    if n > size:
                        raise _err("%s is larger than Size in the index" % fn, "E_VERIFY")
                    h.update(chunk)
                    o.write(chunk)
                o.flush()
                os.fsync(o.fileno())
            if n != size:
                raise _err("%s: size %d does not match the index (%d)" % (fn, n, size), "E_VERIFY")
            if h.hexdigest() != want_sha:
                raise _err("%s: SHA256 does not match the verified index" % fn, "E_VERIFY")
            # verify the signature on the copy, next to a copy of the .sig
            verify_path = os.path.join(os.path.dirname(tmp), base + ".verify")
            os.rename(tmp, verify_path)
            tmp = verify_path
            if os.path.lexists(sig_src):
                sig_tmp = verify_path + ".sig"
                _write_atomic(sig_tmp, _read_regular(sig_src, MAX_SIG, base + ".sig"))
            self._verify_package(tmp, base, want_sha, want_size, sig_tmp)
            os.replace(tmp, dest)
            tmp = None
            if sig_tmp:
                _write_atomic(dest + ".sig", _read_regular(sig_tmp, MAX_SIG, "sig"))
        except BaseException as ex:
            self._emit("repo.fetch.fail", pkg=record.get("name"), ver=record.get("version"),
                       msg=str(ex)[:200])
            raise
        finally:
            for p in (tmp, sig_tmp):
                if p:
                    try:
                        os.unlink(p)
                    except OSError:
                        pass
        self._emit("repo.fetch", pkg=record.get("name"), ver=record.get("version"))
        return dest

    def _verify_package(self, copy_path, base, sha, size, sig_copy):
        """axtrust expects the file name `<name>.axpkg` beside `<name>.axpkg.sig`;
        the copy is named `<name>.axpkg.verify`, so verify through a correctly
        named view in a private directory."""
        d = tempfile.mkdtemp(prefix=".v-", dir=os.path.dirname(copy_path))
        try:
            view = os.path.join(d, base)
            os.link(copy_path, view)
            if sig_copy:
                os.link(sig_copy, view + ".sig")
            self._verify(view, "package", expected_sha256=sha, expected_size=size)
        finally:
            for n in os.listdir(d):
                os.unlink(os.path.join(d, n))
            os.rmdir(d)


def _records_from_text(axrepo, raw, priority, stage):
    """axrepo.load_index works on a path; run it on the exact bytes we verified."""
    d = tempfile.mkdtemp(prefix=".idx-", dir=stage)
    try:
        p = os.path.join(d, "INDEX")
        with open(p, "wb") as f:
            f.write(raw)
        return axrepo.load_index(p, priority=priority)
    finally:
        for n in os.listdir(d):
            os.unlink(os.path.join(d, n))
        os.rmdir(d)


def open_source(base, repo, channel="stable", arch="x86_64", **kw):
    """Open and refresh one source. The channel is explicit; there is no silent
    fallback from dev to stable or back (REPOSITORY.md 8)."""
    r = LocalRepo(base, repo, channel=channel, arch=arch, **kw)
    r.refresh()
    return r


if __name__ == "__main__":
    import argparse
    ap = argparse.ArgumentParser(description="list or check a local ax repository (read only)")
    ap.add_argument("base")
    ap.add_argument("--repo")
    ap.add_argument("--channel", default="stable")
    ap.add_argument("--arch", default="x86_64")
    ap.add_argument("--state-dir")
    ap.add_argument("--allow-unsigned", action="store_true",
                    help="hash-only trust: no signature check (warns)")
    a = ap.parse_args()
    if not a.repo:
        for ch, repos in list_layout(a.base).items():
            for r, arches in repos.items():
                print(ch, r, " ".join(arches))
        sys.exit(0)
    if not a.state_dir:
        print("error: --state-dir is required", file=sys.stderr)
        sys.exit(2)
    v = None
    if a.allow_unsigned:
        print("warning: hash-only, signatures are NOT checked", file=sys.stderr)
        v = _tool("axverify").RepoVerifier(level="hash-only")
    try:
        lr = open_source(a.base, a.repo, a.channel, a.arch, state_dir=a.state_dir, verifier=v)
    except LocalRepoError as ex:
        print("%s: %s" % (ex.code, ex), file=sys.stderr)
        sys.exit(1)
    for w in lr.warnings:
        print("warning:", w, file=sys.stderr)
    for r in lr.packages():
        print(r["name"], r["version"], r["filename"])
