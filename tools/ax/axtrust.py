#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axtrust: client-side trust module for the `ax` package manager.

Implements docs/ax/TRUST.md (draft 4): axsig 1 signature files (Ed25519 via the
`openssl` CLI, SHA-256 via hashlib), the keyring, trust levels
strict / signed / hash-only, INDEX.meta Serial and Expires checks, and the
REVOKED list. Python 3 stdlib plus the openssl CLI (a documented requirement).

Errors: TrustError with .code
  "E_TRUST"   policy failure: unknown, unpinned, expired or revoked signer,
              serial rollback, missing required signature, bad REVOKED list
  "E_VERIFY"  bad signature, malformed .sig, hash or size mismatch

Keyring layout (KEYS = e.g. /etc/ax/keys):
  KEYS/trusted/<keyid>.pub   PEM public key
  KEYS/trusted/<keyid>.meta  text: name, role, created, expires, note
  KEYS/revoked/<keyid>.rev   text: date, reason

This module never writes a private key anywhere except where the caller says.
"""

import base64
import binascii
import calendar
import hashlib
import os
import re
import subprocess
import tempfile
import time

LEVELS = ("strict", "signed", "hash-only")
ROLES = ("root", "repo", "packager")
SPKI_PREFIX = bytes.fromhex("302a300506032b6570032100")
SIG_FIELDS = ("file", "size", "sha256", "signer")
HEX64 = re.compile(r"[0-9a-f]{64}\Z")
TS_RE = re.compile(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ\Z")


class TrustError(Exception):
    def __init__(self, code, msg):
        Exception.__init__(self, "%s: %s" % (code, msg))
        self.code = code
        self.msg = msg


def _trust(msg):
    return TrustError("E_TRUST", msg)


def _verify(msg):
    return TrustError("E_VERIFY", msg)


# ---------- low level ----------

DEFAULT_SCRATCH = "~/.cache/axiovarn/ax-tests"


def scratch_base():
    """Base directory for private scratch dirs. Never the system temp dir:
    $AX_TMPDIR if set (must exist), else ~/.cache/axiovarn/ax-tests (created
    0700 if missing)."""
    base = os.environ.get("AX_TMPDIR")
    if base:
        if not os.path.isdir(base):
            raise TrustError("E_VERIFY", "AX_TMPDIR is not a directory")
        return base
    base = os.path.expanduser(DEFAULT_SCRATCH)
    try:
        os.makedirs(base, mode=0o700, exist_ok=True)
    except OSError as ex:
        raise TrustError("E_VERIFY", "cannot create scratch dir %s: %s" % (base, ex.strerror))
    return base


def _scratch():
    """Private scratch dir for openssl input/output files (statement, signature
    bytes, key copies) under scratch_base(). Mode 0700, removed on every path
    including errors. Use as a context manager. Private keys are never copied
    here; openssl reads them from their own path. Nothing is written to /tmp."""
    td = tempfile.TemporaryDirectory(prefix="axtrust-", dir=scratch_base())
    os.chmod(td.name, 0o700)
    return td


def _openssl(args):
    try:
        return subprocess.run(["openssl"] + args, capture_output=True)
    except OSError as ex:
        raise TrustError("E_VERIFY", "cannot run openssl: %s" % ex)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def raw_pubkey(path, private=False):
    """32 byte raw Ed25519 public key from a PEM public (or private) key file."""
    a = ["pkey", "-in", path, "-outform", "DER"] + (["-pubout"] if private else ["-pubin"])
    r = _openssl(a)
    if r.returncode != 0 or len(r.stdout) != 44 or not r.stdout.startswith(SPKI_PREFIX):
        raise _verify("not an Ed25519 key: %s" % os.path.basename(path))
    return r.stdout[12:]


def keyid(raw):
    return hashlib.sha256(raw).hexdigest()


def keyid_of_pem(path, private=False):
    return keyid(raw_pubkey(path, private))


def parse_ts(s):
    if not TS_RE.match(s):
        raise _verify("bad timestamp %r (want YYYY-MM-DDTHH:MM:SSZ)" % s)
    return calendar.timegm(time.strptime(s, "%Y-%m-%dT%H:%M:%SZ"))


def _write_atomic(path, data):
    d = os.path.dirname(os.path.abspath(path))
    fd, tmp = tempfile.mkstemp(dir=d, prefix=".axtrust-")  # created 0600
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def _kv(text, what, allow_dup=False):
    """Parse 'Key: value' lines (blank lines skipped). Duplicates are errors."""
    out = {}
    for l in text.split("\n"):
        if not l.strip():
            continue
        k, sep, v = l.partition(":")
        if not sep:
            raise _verify("%s: bad line %r" % (what, l[:40]))
        k, v = k.strip(), v.strip()
        if k in out and not allow_dup:
            raise _verify("%s: duplicate field %r" % (what, k))
        out[k] = v
    return out


# ---------- axsig 1 ----------

def generate_key(priv_path):
    """Create an Ed25519 private key (PEM). For tests and tooling. Returns keyid."""
    r = _openssl(["genpkey", "-algorithm", "ed25519", "-out", priv_path])
    if r.returncode != 0:
        raise _verify("openssl genpkey failed: %s" % r.stderr.decode(errors="replace").strip())
    os.chmod(priv_path, 0o600)
    return keyid_of_pem(priv_path, private=True)


def export_public(priv_path, pub_path):
    r = _openssl(["pkey", "-in", priv_path, "-pubout", "-out", pub_path])
    if r.returncode != 0:
        raise _verify("cannot export public key")


def sign_file(path, key_pem, sig_path=None):
    """Write <path>.sig (or sig_path). Returns the signer keyid."""
    kid = keyid_of_pem(key_pem, private=True)
    stmt = ("axsig 1\nfile: %s\nsize: %d\nsha256: %s\nsigner: %s\n"
            % (os.path.basename(path), os.path.getsize(path), sha256_file(path), kid)).encode()
    with _scratch() as t:
        sp, op = os.path.join(t, "stmt"), os.path.join(t, "sig")
        with open(sp, "wb") as f:
            f.write(stmt)
        r = _openssl(["pkeyutl", "-sign", "-inkey", key_pem, "-rawin", "-in", sp, "-out", op])
        if r.returncode != 0:
            raise _verify("openssl sign failed: %s" % r.stderr.decode(errors="replace").strip())
        with open(op, "rb") as f:
            sig = f.read()
    if len(sig) != 64:
        raise _verify("unexpected signature length %d" % len(sig))
    _write_atomic(sig_path or path + ".sig", stmt + b"signature: " + base64.b64encode(sig) + b"\n")
    return kid


class Sig(object):
    """A parsed .sig file. stmt is the exact signed byte string."""

    def __init__(self, file, size, sha256, signer, sig, stmt):
        self.file, self.size, self.sha256, self.signer = file, size, sha256, signer
        self.sig, self.stmt = sig, stmt


def parse_sig(raw, what="sig"):
    """Strict axsig 1 parser. Raises E_VERIFY on any deviation."""
    i = raw.rfind(b"signature: ")
    if i < 0 or (i and raw[i - 1:i] != b"\n"):
        raise _verify("%s: no signature line" % what)
    stmt, last = raw[:i], raw[i:]
    if not last.endswith(b"\n") or last.count(b"\n") != 1:
        raise _verify("%s: signature must be the single final line" % what)
    try:
        sig = base64.b64decode(last[len(b"signature: "):].strip(), validate=True)
    except (binascii.Error, ValueError):
        raise _verify("%s: bad base64" % what)
    if len(sig) != 64:
        raise _verify("%s: signature is %d bytes, want 64" % (what, len(sig)))
    try:
        lines = stmt.decode("utf-8").split("\n")
    except UnicodeDecodeError:
        raise _verify("%s: not UTF-8" % what)
    if b"\r" in stmt or lines[0] != "axsig 1" or lines[-1] != "":
        raise _verify("%s: bad header (want 'axsig 1', LF only)" % what)
    body = lines[1:-1]
    if len(body) != len(SIG_FIELDS):
        raise _verify("%s: want exactly %s, got %d lines" % (what, ", ".join(SIG_FIELDS), len(body)))
    f = {}
    for want, l in zip(SIG_FIELDS, body):
        k, sep, v = l.partition(": ")
        if not sep or k != want:
            raise _verify("%s: expected field %r, got %r" % (what, want, l[:40]))
        f[k] = v
    if not re.fullmatch(r"(0|[1-9][0-9]*)", f["size"]):
        raise _verify("%s: size is not canonical decimal" % what)
    if not HEX64.match(f["sha256"]):
        raise _verify("%s: bad sha256" % what)
    if not HEX64.match(f["signer"]):
        raise _verify("%s: bad signer id" % what)
    return Sig(f["file"], int(f["size"]), f["sha256"], f["signer"], sig, stmt)


def _check_signature(sig, pub_path):
    with _scratch() as t:
        a, b = os.path.join(t, "stmt"), os.path.join(t, "sig")
        with open(a, "wb") as f:
            f.write(sig.stmt)
        with open(b, "wb") as f:
            f.write(sig.sig)
        r = _openssl(["pkeyutl", "-verify", "-pubin", "-inkey", pub_path, "-rawin", "-in", a, "-sigfile", b])
    return r.returncode == 0


# ---------- keyring ----------

class Keyring(object):
    def __init__(self, keys_dir):
        self.dir = keys_dir
        self.trusted = os.path.join(keys_dir, "trusted")
        self.revoked = os.path.join(keys_dir, "revoked")

    def is_revoked(self, kid):
        return os.path.exists(os.path.join(self.revoked, kid + ".rev"))

    def pub_path(self, kid):
        p = os.path.join(self.trusted, kid + ".pub")
        return p if os.path.isfile(p) else None

    def meta(self, kid):
        """Key metadata dict ({} when there is no .meta file)."""
        p = os.path.join(self.trusted, kid + ".meta")
        if not os.path.isfile(p):
            return {}
        with open(p, encoding="utf-8") as f:
            return _kv(f.read(), "key meta " + kid[:16])

    def role(self, kid):
        return self.meta(kid).get("role")

    def keys(self):
        if not os.path.isdir(self.trusted):
            return []
        return sorted(n[:-4] for n in os.listdir(self.trusted) if n.endswith(".pub"))

    def add_trusted(self, pub_pem, name, role, expires=None, note="", created=None):
        """Import a public key. The caller (ax key import) shows the fingerprint
        and asks for confirmation first; there is no silent trust. Returns keyid."""
        if role not in ROLES:
            raise _trust("unknown role %r (want %s)" % (role, ", ".join(ROLES)))
        kid = keyid_of_pem(pub_pem)
        os.makedirs(self.trusted, exist_ok=True)
        with open(pub_pem, "rb") as f:
            _write_atomic(os.path.join(self.trusted, kid + ".pub"), f.read())
        lines = ["name: " + name.replace("\n", " "), "role: " + role,
                 "created: " + (created or time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()))]
        if expires:
            parse_ts(expires)
            lines.append("expires: " + expires)
        if note:
            lines.append("note: " + note.replace("\n", " "))
        _write_atomic(os.path.join(self.trusted, kid + ".meta"), ("\n".join(lines) + "\n").encode())
        return kid

    def revoke(self, kid, reason="", date=None):
        """Local revocation. Wins over everything (TRUST.md 6)."""
        if not HEX64.match(kid):
            raise _trust("bad key id")
        os.makedirs(self.revoked, exist_ok=True)
        d = date or time.strftime("%Y-%m-%d", time.gmtime())
        _write_atomic(os.path.join(self.revoked, kid + ".rev"),
                      ("date: %s\nreason: %s\n" % (d, reason.replace("\n", " "))).encode())

    def unrevoke(self, kid):
        p = os.path.join(self.revoked, kid + ".rev")
        if os.path.exists(p):
            os.unlink(p)

    def check_usable(self, kid, now=None, allowed=None):
        """Return the trusted pub path or raise E_TRUST."""
        short = kid[:16]
        if self.is_revoked(kid):
            raise _trust("signer %s is revoked" % short)
        pub = self.pub_path(kid)
        if not pub:
            raise _trust("signer %s not in keyring (import it with: ax key import)" % short)
        if allowed is not None and kid not in allowed:
            raise _trust("signer %s is not one of this repo's pinned keys" % short)
        exp = self.meta(kid).get("expires")
        if exp and parse_ts(exp) < (time.time() if now is None else now):
            raise _trust("signer %s expired on %s" % (short, exp))
        return pub


# ---------- verifying files ----------

def verify_file(path, keyring=None, pubkey=None, sig_path=None, allowed=None, now=None):
    """Verify path against its detached .sig. Returns the signer keyid.

    Order (TRUST.md 2): parse strictly, check name/size/sha256, check the signer
    (revoked, trusted, pinned, expired), then the Ed25519 signature.
    Give a Keyring, or an explicit pubkey PEM (a keyring, if also given, is still
    consulted for revocation). Never skips on error."""
    name = os.path.basename(path)
    sp = sig_path or path + ".sig"
    if not os.path.isfile(sp):
        raise _trust("no signature: %s" % os.path.basename(sp))
    with open(sp, "rb") as f:
        raw = f.read(4096)
        if f.read(1):
            raise _verify("%s: signature file too large" % os.path.basename(sp))
    sig = parse_sig(raw, os.path.basename(sp))
    if sig.file != name:
        raise _verify("%s: signs %r, not this file" % (os.path.basename(sp), sig.file))
    if sig.size != os.path.getsize(path):
        raise _verify("%s: size differs from the signature" % name)
    if sig.sha256 != sha256_file(path):
        raise _verify("%s: sha256 differs from the signature" % name)
    if pubkey:
        if keyring and keyring.is_revoked(sig.signer):
            raise _trust("signer %s is revoked" % sig.signer[:16])
        if keyid_of_pem(pubkey) != sig.signer:
            raise _trust("signer %s is not the given key" % sig.signer[:16])
        pub = pubkey
    elif keyring:
        pub = keyring.check_usable(sig.signer, now, allowed)
        if keyid_of_pem(pub) != sig.signer:
            raise _trust("keyring file for %s holds a different key" % sig.signer[:16])
    else:
        raise _trust("no keyring or public key given")
    if not _check_signature(sig, pub):
        raise _verify("%s: signature does not verify" % name)
    return sig.signer


# ---------- trust levels ----------

class Policy(object):
    """Per-repo trust policy (repos.d/<name>.conf: trust, keys, allow_unsigned, on_expired)."""

    def __init__(self, level="signed", keys=None, allow_unsigned=False, on_expired="warn"):
        if level not in LEVELS:
            raise _trust("unknown trust level %r (want %s)" % (level, ", ".join(LEVELS)))
        if on_expired not in ("warn", "fail"):
            raise _trust("on_expired must be warn or fail")
        keys = list(keys) if keys else None
        if level == "strict" and not keys:
            raise _trust("strict needs pinned keys (keys = ...)")
        if level == "hash-only" and not allow_unsigned:
            raise _trust("hash-only needs allow_unsigned = yes")
        self.level, self.keys = level, keys
        self.allow_unsigned, self.on_expired = allow_unsigned, on_expired


def check_index_file(path, policy, keyring, now=None):
    """INDEX, INDEX.meta or REVOKED: signature required at strict and signed.
    Returns the signer keyid, or None at hash-only (nothing checked)."""
    if policy.level == "hash-only":
        return None
    return verify_file(path, keyring=keyring, allowed=policy.keys, now=now)


def check_package(path, policy, keyring, expected_sha256, expected_size=None, override=False, now=None):
    """Verify an archive. SHA-256 (and size, if given) from the verified index
    are ALWAYS checked, even with override. Signature: strict requires one,
    signed checks it if present, hash-only (and override) skips it. override
    still refuses a signer that is locally revoked.
    Returns the signer keyid or None."""
    if expected_size is not None and os.path.getsize(path) != expected_size:
        raise _verify("%s: size differs from the index" % os.path.basename(path))
    if sha256_file(path) != expected_sha256:
        raise _verify("%s: sha256 differs from the index" % os.path.basename(path))
    if override:
        # --no-verify skips signature checks but never a local revocation
        # (TRUST.md 4.1): if a readable .sig names a revoked signer, refuse.
        try:
            with open(path + ".sig", "rb") as f:
                signer = parse_sig(f.read(4096), os.path.basename(path) + ".sig").signer
        except (OSError, TrustError):
            return None
        if keyring.is_revoked(signer):
            raise _trust("signer %s is revoked" % signer[:16])
        return None
    if policy.level == "hash-only":
        return None
    have = os.path.isfile(path + ".sig")
    if not have:
        if policy.level == "strict":
            raise _trust("%s: signature required at level strict" % os.path.basename(path))
        return None
    return verify_file(path, keyring=keyring, allowed=policy.keys, now=now)


# ---------- INDEX.meta ----------

def parse_meta(text):
    m = _kv(text, "INDEX.meta")
    for k in ("Serial", "Expires"):
        if k not in m:
            raise _verify("INDEX.meta: missing %s" % k)
    if not re.fullmatch(r"\d+", m["Serial"]):
        raise _verify("INDEX.meta: bad Serial")
    parse_ts(m["Expires"])
    if "Revoked-Serial" in m and not re.fullmatch(r"\d+", m["Revoked-Serial"]):
        raise _verify("INDEX.meta: bad Revoked-Serial")
    return m


def check_meta(meta, stored_serial=None, on_expired="warn", now=None, allow_rollback=False):
    """Serial and Expires rules (TRUST.md 5). Returns a list of warning strings.
    stored_serial is the highest serial seen for this source (None if none)."""
    warns = []
    serial = int(meta["Serial"])
    if stored_serial is not None and serial < stored_serial and not allow_rollback:
        raise _trust("index Serial %d is lower than the stored %d (rollback or freeze)" % (serial, stored_serial))
    if parse_ts(meta["Expires"]) < (time.time() if now is None else now):
        msg = "index expired on %s" % meta["Expires"]
        if on_expired == "fail":
            raise _trust(msg)
        warns.append(msg)
    return warns


def check_index_hash(meta, index_path):
    """INDEX.meta's INDEX-SHA256 must match the INDEX file."""
    want = meta.get("INDEX-SHA256", "")
    if want != sha256_file(index_path):
        raise _verify("INDEX does not match INDEX-SHA256 in INDEX.meta")


def need_revoked_fetch(meta, stored_revoked_serial):
    """True when REVOKED must be fetched (REPOSITORY.md 6a)."""
    rs = meta.get("Revoked-Serial")
    if rs is None:
        return False
    return stored_revoked_serial is None or int(rs) > stored_revoked_serial


# ---------- REVOKED ----------

class Revoked(object):
    def __init__(self, serial, date, entries):
        self.serial, self.date = serial, date
        self.entries = entries  # list of (keyid, date, reason)

    def keyids(self):
        return [e[0] for e in self.entries]


def parse_revoked(raw):
    """Strict parser for 'axrevoked 1' (TRUST.md 6). Unknown lines fail closed."""
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        raise _verify("REVOKED: not UTF-8")
    lines = text.split("\n")
    if "\r" in text or not lines or lines[0] != "axrevoked 1" or lines[-1] != "":
        raise _verify("REVOKED: bad header (want 'axrevoked 1', LF only)")
    lines = lines[1:-1]
    hdr = {}
    i = 0
    while i < len(lines) and lines[i] != "":
        k, sep, v = lines[i].partition(": ")
        if not sep or k not in ("Serial", "Date") or k in hdr:
            raise _verify("REVOKED: bad header line %r" % lines[i][:40])
        hdr[k] = v
        i += 1
    if "Serial" not in hdr or "Date" not in hdr or not re.fullmatch(r"\d+", hdr["Serial"]):
        raise _verify("REVOKED: need Serial and Date")
    parse_ts(hdr["Date"])
    if i >= len(lines):
        raise _verify("REVOKED: missing blank line after header")
    entries = []
    seen = set()
    for l in lines[i + 1:]:
        m = re.fullmatch(r"([0-9a-f]{64}) (\d{4}-\d\d-\d\d) ?(.*)", l)
        if not m or m.group(1) in seen:
            raise _verify("REVOKED: bad or duplicate entry %r" % l[:40])
        seen.add(m.group(1))
        entries.append((m.group(1), m.group(2), m.group(3)))
    return Revoked(int(hdr["Serial"]), hdr["Date"], entries)


def _signer_of(path):
    with open(path + ".sig", "rb") as f:
        return parse_sig(f.read(4096), os.path.basename(path) + ".sig").signer


def load_revoked(path, keyring, stored_serial=None, now=None):
    """Verify and parse REVOKED. The signer may be any trusted key (root keys are
    usually not pinned in a repo's `keys`), so no pin check here; the signer
    rule below decides what it may revoke."""
    verify_file(path, keyring=keyring, now=now)
    signer = _signer_of(path)
    with open(path, "rb") as f:
        rv = parse_revoked(f.read())
    if stored_serial is not None and rv.serial < stored_serial:
        raise _trust("REVOKED Serial %d is lower than the stored %d" % (rv.serial, stored_serial))
    if keyring.role(signer) != "root":
        bad = [k for k in rv.keyids() if k != signer]
        if bad:
            raise _trust("signer %s (not root) may only revoke itself, list names %s" % (signer[:16], bad[0][:16]))
    return rv


def apply_revoked(rv, keyring):
    """Merge a verified list into KEYS/revoked/. Returns the newly revoked ids."""
    new = []
    for kid, date, reason in rv.entries:
        if not keyring.is_revoked(kid):
            keyring.revoke(kid, reason, date)
            new.append(kid)
    return new


# ---------- official sources and the reserved ax- prefix ----------

def is_official_signer(keyring, kid):
    """A key is official when its .meta says 'official: yes'. Only the
    axiovarn-keyring package installs such keys; `ax key import` never sets it."""
    return keyring.meta(kid).get("official") == "yes"


def check_reserved_prefix(pkg_name, index_signer, keyring, override=False):
    """FORMAT.md 2.2: names starting with 'ax-' are reserved for the official
    repos. index_signer is the keyid that signed the source's verified INDEX
    (None when nothing was verified, e.g. hash-only). Raises E_TRUST. Call this
    for every package at plan time. override=True is the per-run
    --allow-reserved-names flag: returns True when the override was actually
    needed (the caller must then warn, list it in the plan and log a
    trust.override event with flag and reason), else False."""
    if not pkg_name.startswith("ax-"):
        return False
    if index_signer is None or not is_official_signer(keyring, index_signer):
        if override:
            return True
        raise _trust("package %r uses the reserved ax- prefix but its source is not an official repo" % pkg_name)
    return False
