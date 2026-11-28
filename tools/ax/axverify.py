#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axverify: signature verifier interface for the `ax` package manager (T039).

One small interface between the ax client and whatever can check an axsig 1
signature (docs/ax/TRUST.md section 2). Python 3 stdlib only.

Backends
  stub     DEFAULT. Fails closed: verify_file() returns a failed Result for
           EVERYTHING, even a perfectly valid signature. It exists so a client
           without a crypto library can never report "verified". It does no
           crypto and reads no keys.
  openssl  Host `openssl` CLI through tools/ax/axtrust.py. Enabled only when the
           environment variable AX_ALLOW_HOST_OPENSSL=1 is set (tests and
           development on Mother). Requesting it without the variable raises
           VerifyError; it never falls back to the stub silently or the other
           way round.

Hook for the real crypto library (L16, T042)
  A backend is a callable `factory(keyring=None, **options) -> Verifier`.
  Register it with register_backend("name", factory), then select it with
  get_verifier("name") or AX_VERIFY_BACKEND=name. A T042 module should expose a
  Verifier subclass whose verify_file() returns Result objects and must never
  raise for a bad signature (raise VerifyError only for programmer or
  configuration errors). Set `is_real = True` on it. Nothing in this file
  imports T042 code; it does not exist yet.

Contract
  Verifier.verify_file(path, sig_path=None, allowed=None, now=None) -> Result
    Result.ok       True only if the signature, the size and SHA-256, and the
                    signer policy (revoked, trusted, pinned, expired) all pass.
    Result.signer   keyid (64 hex) when known, else None.
    Result.code     None when ok, else "E_TRUST" or "E_VERIFY" (TRUST.md 10).
    Result.reason   short human text. Never contains key material.
  Callers must treat anything but `ok is True` as unverified. They must also
  check `verifier.is_real`: with the stub a failure is expected, so the client
  can say "no verifier available" instead of "bad signature".
  Trust levels (strict, signed, hash-only), overrides and the `ax-` prefix rule
  stay in the caller (axtrust.Policy); this module only answers "is this one
  file signed by an acceptable key?".

This module never generates, stores or ships keys.
"""

import os

ENV_BACKEND = "AX_VERIFY_BACKEND"
ENV_ALLOW_OPENSSL = "AX_ALLOW_HOST_OPENSSL"
DEFAULT_BACKEND = "stub"


class VerifyError(Exception):
    """Configuration or programming error (unknown backend, openssl not allowed).
    Never raised for a signature that merely fails to verify."""


class Result(object):
    __slots__ = ("ok", "signer", "code", "reason")

    def __init__(self, ok, signer=None, code=None, reason=""):
        self.ok = ok is True
        self.signer = signer
        self.code = None if self.ok else (code or "E_VERIFY")
        self.reason = reason

    def __bool__(self):
        return self.ok

    def __repr__(self):
        return "Result(ok=%r, signer=%r, code=%r, reason=%r)" % (
            self.ok, self.signer, self.code, self.reason)


class Verifier(object):
    name = "base"
    is_real = False

    def verify_file(self, path, sig_path=None, allowed=None, now=None):
        raise NotImplementedError


class StubVerifier(Verifier):
    """Fails closed. Verifies nothing."""
    name = "stub"
    is_real = False

    def __init__(self, keyring=None, **options):
        pass

    def verify_file(self, path, sig_path=None, allowed=None, now=None):
        return Result(False, None, "E_VERIFY",
                      "stub verifier: no crypto backend configured, "
                      "nothing is verified")


class OpenSSLVerifier(Verifier):
    """Host openssl through axtrust.verify_file. Tests and development only."""
    name = "openssl"
    is_real = True

    def __init__(self, keyring=None, **options):
        if os.environ.get(ENV_ALLOW_OPENSSL) != "1":
            raise VerifyError("backend 'openssl' needs %s=1 (host openssl is "
                              "for tests only)" % ENV_ALLOW_OPENSSL)
        if keyring is None:
            raise VerifyError("backend 'openssl' needs a keyring "
                              "(axtrust.Keyring)")
        self.keyring = keyring

    def verify_file(self, path, sig_path=None, allowed=None, now=None):
        import axtrust  # imported late: the stub must work without it
        try:
            signer = axtrust.verify_file(path, keyring=self.keyring,
                                         sig_path=sig_path, allowed=allowed,
                                         now=now)
        except axtrust.TrustError as ex:
            return Result(False, None, ex.code, ex.msg)
        except OSError as ex:
            return Result(False, None, "E_VERIFY", "cannot read file: %s" % ex)
        return Result(True, signer)


_BACKENDS = {"stub": StubVerifier, "openssl": OpenSSLVerifier}


def register_backend(name, factory):
    """Add a backend (hook for L16's T042 library). Built-in names cannot be
    replaced, so a stray import cannot swap the fail-closed stub."""
    if not name or name in ("stub", "openssl"):
        raise VerifyError("backend name %r is reserved" % name)
    if name in _BACKENDS:
        raise VerifyError("backend %r already registered" % name)
    _BACKENDS[name] = factory


def backends():
    return sorted(_BACKENDS)


def get_verifier(name=None, keyring=None, **options):
    """Return a Verifier. name defaults to $AX_VERIFY_BACKEND, then 'stub'."""
    name = name or os.environ.get(ENV_BACKEND) or DEFAULT_BACKEND
    try:
        factory = _BACKENDS[name]
    except KeyError:
        raise VerifyError("unknown verify backend %r (have: %s)"
                          % (name, ", ".join(backends())))
    return factory(keyring=keyring, **options)


# ---------- archive-level helper used by the transaction code ----------

LEVELS = ("strict", "signed", "hash-only")


def _sha256_bytes(b):
    import hashlib
    return hashlib.sha256(b).hexdigest()


def _sha256_file(path):
    import hashlib
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_archive(path, sha256, level="signed", verifier=None, keys=None,
                   size=None, no_verify=False, keyring=None, now=None,
                   require_sig=False):
    """Check one package archive against the hash from the (already verified)
    index and the repo trust level (TRUST.md 4).

    Returns (ok, code, msg, level_used):
      ok          True only if every required check passed.
      code        None, "E_VERIFY" (hash, size or signature wrong) or
                  "E_TRUST" (policy: signature required, signer unknown,
                  pinned, expired or revoked, no real verifier).
      msg         short text, no key material.
      level_used  the level actually applied: the given level, or "hash-only"
                  when no_verify is set (the caller logs trust.override).
    SHA-256 and size are ALWAYS checked, including with no_verify.
    CALLER CONTRACT: `sha256` and `size` must come from an INDEX that
    verify_index accepted (IndexResult.package_entry), never from a file the
    caller has not verified, a package's own metadata or the network response
    itself. Prefer verify_package_from_index(), which enforces this.
    strict: a .sig is required, signer must be in `keys` (pinned keyids).
    signed: a .sig is checked if present (the signed index vouches for the hash;
            TRUST.md 4: "checked if present"). `sha256` MUST come from an index
            that verify_index accepted. require_sig=True makes a package
            signature mandatory at `signed` too (owner opt-in, stricter than
            the doc default).
    hash-only: no signature check.
    A .sig that is present at strict or signed is verified with `verifier`
    (default: get_verifier(), i.e. the fail-closed stub, so the answer is
    False without a real backend). Nothing here ever returns ok on an error.
    """
    if level not in LEVELS:
        return (False, "E_TRUST", "unknown trust level %r" % (level,), level)
    used = "hash-only" if no_verify else level
    name = os.path.basename(path)
    try:
        if size is not None and os.path.getsize(path) != size:
            return (False, "E_VERIFY", "%s: size differs from the index" % name, used)
        if _sha256_file(path) != sha256:
            return (False, "E_VERIFY", "%s: sha256 differs from the index" % name, used)
    except OSError as ex:
        return (False, "E_VERIFY", "%s: cannot read: %s" % (name, ex), used)
    sigp = path + ".sig"
    have_sig = os.path.isfile(sigp)
    if no_verify or level == "hash-only":
        if no_verify and have_sig and keyring is not None:
            # --no-verify never overrides a local revocation (TRUST.md 4.1)
            try:
                import axtrust
                with open(sigp, "rb") as f:
                    signer = axtrust.parse_sig(f.read(4096), name + ".sig").signer
                if keyring.is_revoked(signer):
                    return (False, "E_TRUST", "signer %s is revoked" % signer[:16], used)
            except (OSError, Exception):
                pass  # unreadable .sig: nothing to revoke-check, hash already passed
        return (True, None, "hash ok, signature not checked", used)
    if not have_sig:
        if level == "strict" or require_sig:
            return (False, "E_TRUST", "%s: signature required at level %s" % (name, level), used)
        return (True, None, "hash ok, no package signature", used)
    if level == "strict" and not keys:
        return (False, "E_TRUST", "strict needs pinned keys", used)
    v = verifier or get_verifier(keyring=keyring)
    r = v.verify_file(path, sig_path=sigp, allowed=list(keys) if keys else None, now=now)
    if not r.ok:
        return (False, r.code or "E_VERIFY", r.reason, used)
    return (True, None, "signed by %s" % (r.signer or "?")[:16], used)


# ---------- repository index ----------

class IndexResult(Result):
    """Result plus index facts. `serial` (int) is set once INDEX.meta parsed and
    is what the caller stores after a successful update. `warnings` is a list of
    strings (for example an expired index with on_expired = warn)."""
    __slots__ = ("serial", "warnings", "level_used", "meta", "_entries")

    def __init__(self, ok, signer=None, code=None, reason="", serial=None,
                 warnings=None, level_used=None, meta=None, entries=None):
        Result.__init__(self, ok, signer, code, reason)
        self.serial = serial
        self.warnings = list(warnings or [])
        self.level_used = level_used
        self.meta = meta
        # Package entries exist ONLY on an accepted index (ok is True).
        self._entries = dict(entries or {}) if self.ok else {}

    def package_entry(self, filename):
        """(sha256, size) for an archive file name, from the INDEX that
        verify_index accepted. Raises Refused("E_TRUST") if this result is not
        ok or the file is not listed. This is the only supported source of the
        hash and size passed to verify_archive (see verify_package_from_index)."""
        if not self.ok:
            raise Refused("E_TRUST", "index was not accepted: %s" % self.reason)
        try:
            return self._entries[filename]
        except KeyError:
            raise Refused("E_TRUST", "%s is not listed in the verified index" % filename)


def _parse_index_entries(data):
    """Filename -> (sha256, size) from INDEX bytes (REPOSITORY.md 5: header
    stanza, then blank-line separated `Key: value` stanzas)."""
    out = {}
    for stanza in data.decode("utf-8").split("\n\n"):
        kv = {}
        for line in stanza.split("\n"):
            if ": " in line and not line.startswith(" "):
                k, v = line.split(": ", 1)
                kv.setdefault(k, v)
        if "Filename" in kv and "SHA256" in kv and "Size" in kv:
            if len(kv["SHA256"]) != 64 or not kv["Size"].isdigit():
                continue
            out[kv["Filename"]] = (kv["SHA256"], int(kv["Size"]))
    return out


def verify_index(index_path, meta_path, level="signed", verifier=None, keys=None,
                 stored_serial=None, on_expired="warn", allow_rollback=False,
                 no_verify=False, now=None, keyring=None):
    """Verify a repo INDEX and INDEX.meta (TRUST.md 5, REPOSITORY.md 6).

    Order: INDEX.meta.sig (strict, signed), parse INDEX.meta, INDEX-SHA256 binds
    INDEX to it, INDEX.sig as defence in depth, then Serial rollback and Expires.
    Signature files are <meta_path>.sig and <index_path>.sig.
    level: strict | signed | hash-only. strict and signed REQUIRE both
    signatures (missing is E_TRUST); strict needs pinned `keys`. hash-only (or
    no_verify) checks no signature but still the INDEX-SHA256 binding and the
    serial and expiry rules. The default verifier is the fail-closed stub, so
    without a real backend strict and signed always fail.
    Returns IndexResult; on success `.serial` is the value to store. Serial
    rollback and `on_expired = fail` give E_TRUST. A corrupt meta or hash
    mismatch gives E_VERIFY. Nothing returns ok on an error."""
    import axtrust
    if level not in LEVELS:
        return IndexResult(False, None, "E_TRUST", "unknown trust level %r" % (level,), level_used=level)
    used = "hash-only" if no_verify else level
    fail = lambda code, msg, **kw: IndexResult(False, None, code, msg, level_used=used, **kw)
    signed = used in ("strict", "signed")
    signer = None
    mname, iname = os.path.basename(meta_path), os.path.basename(index_path)
    if signed:
        if used == "strict" and not keys:
            return fail("E_TRUST", "strict needs pinned keys")
        v = verifier or get_verifier(keyring=keyring)
        for p in (meta_path, index_path):
            if not os.path.isfile(p + ".sig"):
                return fail("E_TRUST", "%s: signature required at level %s" % (os.path.basename(p), used))
        r = v.verify_file(meta_path, sig_path=meta_path + ".sig",
                          allowed=list(keys) if keys else None, now=now)
        if not r.ok:
            return fail(r.code or "E_VERIFY", r.reason)
        signer = r.signer
    try:
        with open(meta_path, "r", encoding="utf-8") as f:
            meta = axtrust.parse_meta(f.read())
        axtrust.check_index_hash(meta, index_path)
        with open(index_path, "rb") as f:
            index_bytes = f.read()
        if _sha256_bytes(index_bytes) != meta.get("INDEX-SHA256"):
            return fail("E_VERIFY", "INDEX changed while it was being verified")
        entries = _parse_index_entries(index_bytes)
    except axtrust.TrustError as ex:
        return fail(ex.code, ex.msg)
    except (OSError, UnicodeDecodeError) as ex:
        return fail("E_VERIFY", "cannot read %s or %s: %s" % (mname, iname, ex))
    if signed:
        r = v.verify_file(index_path, sig_path=index_path + ".sig",
                          allowed=list(keys) if keys else None, now=now)
        if not r.ok:
            return fail(r.code or "E_VERIFY", r.reason, meta=meta)
    try:
        warns = axtrust.check_meta(meta, stored_serial=stored_serial,
                                   on_expired=on_expired, now=now,
                                   allow_rollback=allow_rollback)
    except axtrust.TrustError as ex:
        return fail(ex.code, ex.msg, meta=meta)
    return IndexResult(True, signer, None, "index ok", serial=int(meta["Serial"]),
                       warnings=warns, level_used=used, meta=meta, entries=entries)


# ---------- adapter for axlocalrepo (W07) ----------

class Refused(VerifyError):
    """Raised by RepoVerifier.verify when a file is refused. .code is E_TRUST or E_VERIFY."""

    def __init__(self, code, msg):
        VerifyError.__init__(self, "%s: %s" % (code, msg))
        self.code = code
        self.msg = msg


class RepoVerifier(object):
    """verify(path, kind, expected_sha256=None, expected_size=None) -> signer or None.

    kind: meta | index | revoked | package. Raises Refused to refuse; returns the
    signer keyid when a signature was verified, None when none was required or
    checked (hash-only, or an unsigned package at level signed). `role(keyid)`
    returns the key's role from the keyring, or None. kind "revoked" is not
    pin-checked (a root signer need not be pinned, TRUST.md 6). Whole-index checks with
    serial and expiry are done by verify_index, not here."""

    def __init__(self, level="signed", verifier=None, keys=None, keyring=None,
                 no_verify=False, now=None, require_package_sig=False):
        if level not in LEVELS:
            raise VerifyError("unknown trust level %r" % (level,))
        self.require_package_sig = require_package_sig
        self.level, self.keys, self.keyring = level, keys, keyring
        self.no_verify, self.now = no_verify, now
        self.verifier = verifier or get_verifier(keyring=keyring)

    def role(self, keyid):
        if self.keyring is None:
            return None
        try:
            return self.keyring.role(keyid)
        except Exception:
            return None

    def verify(self, path, kind, expected_sha256=None, expected_size=None):
        if kind == "package":
            if expected_sha256 is None:
                raise Refused("E_VERIFY", "package check needs expected_sha256")
            ok, code, msg, _ = verify_archive(
                path, expected_sha256, level=self.level, verifier=self.verifier,
                keys=self.keys, size=expected_size, no_verify=self.no_verify,
                keyring=self.keyring, now=self.now,
                require_sig=self.require_package_sig)
            if not ok:
                raise Refused(code or "E_VERIFY", msg)
            sp = path + ".sig"
            if self.no_verify or self.level == "hash-only" or not os.path.isfile(sp):
                return None
            return self.verifier.verify_file(path, sig_path=sp, allowed=self.keys,
                                             now=self.now).signer
        if kind not in ("meta", "index", "revoked"):
            raise Refused("E_VERIFY", "unknown kind %r" % (kind,))
        name = os.path.basename(path)
        try:
            if expected_size is not None and os.path.getsize(path) != expected_size:
                raise Refused("E_VERIFY", "%s: size differs" % name)
            if expected_sha256 is not None and _sha256_file(path) != expected_sha256:
                raise Refused("E_VERIFY", "%s: sha256 differs" % name)
        except OSError as ex:
            raise Refused("E_VERIFY", "%s: cannot read: %s" % (name, ex))
        if self.no_verify or self.level == "hash-only":
            return None
        # REVOKED may be signed by a root key that is not in the repo's pinned
        # keys (TRUST.md 6, axtrust.load_revoked): no pin check for it. The
        # signer must still be a trusted, unrevoked, unexpired key, and the
        # reader applies the signer-role rule through role().
        pins = None if kind == "revoked" else self.keys
        if self.level == "strict" and not pins and kind != "revoked":
            raise Refused("E_TRUST", "strict needs pinned keys")
        if not os.path.isfile(path + ".sig"):
            raise Refused("E_TRUST", "%s: signature required at level %s" % (name, self.level))
        r = self.verifier.verify_file(path, sig_path=path + ".sig", allowed=pins, now=self.now)
        if not r.ok:
            raise Refused(r.code or "E_VERIFY", r.reason)
        return r.signer


def verify_package_from_index(path, index_result, filename=None, **kw):
    """verify_archive() with sha256 and size taken from an accepted IndexResult.
    The index Filename is `filename` if given (exactly as written in the INDEX),
    else the archive's base name, else `../any/<base name>` (REPOSITORY.md 3:
    Arch: any packages are listed with that Filename). Only names that are
    literally in the verified index can match. Refuses (E_TRUST) if the index was
    not accepted or does not list the file. Other keyword arguments go to
    verify_archive."""
    base = os.path.basename(path)
    names = [filename] if filename else [base, "../any/" + base]
    entry = None
    err = None
    for n in names:
        try:
            entry = index_result.package_entry(n)
            break
        except Refused as ex:
            err = ex
    if entry is None:
        return (False, err.code, err.msg, kw.get("level", "signed"))
    sha, size = entry
    kw.pop("size", None)
    return verify_archive(path, sha, size=size, **kw)
