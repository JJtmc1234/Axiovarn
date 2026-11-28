#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Axiovarn installer authorization parser prototype (T015 / W04).

Pure string/data logic. It NEVER opens a device or any file under /dev.
Devices are identified by (by-id name, serial) strings supplied by the caller,
never by kernel names such as nvme0n1 or sda.
See docs/installer/04-authorization.md.
"""
import hashlib
import re
import secrets
import time

OPS = ("create-table", "create-partition", "delete-partition",
       "resize-partition", "format", "write-bootloader", "wipe-device",
       "set-boot-order", "unprotect", "restore-table")
DESTRUCTIVE = {"create-table", "delete-partition", "resize-partition",
               "format", "wipe-device", "restore-table"}
# restore-table (W12 recovery) is bound to the digest of the backup manifest being restored, so a
# restore authorization can never authorize a fresh table or a wipe, and vice versa. It is NOT
# interactive only: unattended recovery needs it, with the exact digest flag.
MANIFEST_OPS = {"restore-table"}
# Never authorizable unattended: boot-order changes always prompt (INV-30);
# removing protection is its own explicit, logged, interactive-only action (INV-13).
INTERACTIVE_ONLY = {"set-boot-order", "unprotect"}
KERNEL_NAME = re.compile(r"^(/dev/)?(nvme\d+n\d+(p\d+)?|sd[a-z]+\d*|vd[a-z]+\d*|hd[a-z]+\d*|mmcblk\d+(p\d+)?|loop\d+)$")
BYID = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._:+-]{3,127}$")
SERIAL = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{1,63}")
HASH = re.compile(r"^[0-9a-f]{64}$")
DEFAULT_TTL = 600   # INV-12: interactive authorization expires after 10 minutes
MAX_TTL = 600


class AuthError(Exception):
    """Authorization refused. The message is safe to show the user."""


def _norm_hash(h):
    """Accept bare 64 lowercase hex or W05's "sha256:<hex>" form; return bare hex."""
    if not isinstance(h, str):
        raise AuthError("plan hash must be a string")
    if h.startswith("sha256:"):
        h = h[7:]
    if not HASH.fullmatch(h):
        raise AuthError("plan hash must be 64 lowercase hex characters")
    return h


def _check_device(dev_id, serial):
    if not isinstance(dev_id, str) or not isinstance(serial, str):
        raise AuthError("device id and serial must be text")
    if KERNEL_NAME.fullmatch(dev_id):
        raise AuthError("kernel device names are not accepted; use the by-id name")
    if not BYID.fullmatch(dev_id):
        raise AuthError("malformed device id")
    if not SERIAL.fullmatch(serial):
        raise AuthError("malformed serial")


def _manifest(op, manifest_digest):
    """restore-table needs a manifest digest (bare 64 hex or sha256:<hex>); other ops must not have one."""
    if op in MANIFEST_OPS:
        if manifest_digest is None:
            raise AuthError(f"{op} requires the backup manifest digest")
        return _norm_hash(manifest_digest)
    if manifest_digest is not None:
        raise AuthError(f"{op} does not take a manifest digest")
    return None


def expected_phrase(op, dev_id, serial, manifest_digest=None):
    """The exact line the user must type. No defaults, no abbreviations.
    restore-table also names the manifest digest being restored."""
    md = _manifest(op, manifest_digest)
    return f"{op.upper()} {dev_id} {serial}" + (f" {md}" if md else "")


class _NoProtected:
    """The ONLY way to say "no device is protected" (same meaning as the "!none" line in
    the list file read by W08's guard). An empty list, "" or None never means that."""
    _axiovarn_no_protected = True   # recognised by marker, so a second import of this module still agrees

    def __repr__(self):
        return "NO_PROTECTED"


NO_PROTECTED = _NoProtected()


def protected_set(ps):
    """Validate the authoritative protected list and return a frozenset of serials.
    Accepted: a list/tuple/set/frozenset of non-empty str (exact equality is used),
    or the NO_PROTECTED sentinel. Refused (fail closed, INV-57): None, str, bytes,
    an empty collection, non-str or blank elements, more than 64 entries."""
    if getattr(ps, "_axiovarn_no_protected", False) is True and type(ps).__name__ == "_NoProtected":
        return frozenset()
    if not isinstance(ps, (list, tuple, set, frozenset)):
        raise AuthError("protected list must be a collection of serials, or NO_PROTECTED (fail closed)")
    if not ps or len(ps) > 64:
        raise AuthError("protected list is empty or too long; use NO_PROTECTED for an intentionally empty list")
    for x in ps:
        if not isinstance(x, str) or not x or x != x.strip() or len(x.encode("utf-8", "replace")) >= 96 or "\n" in x or "\r" in x or x.startswith(("#", "!")):
            raise AuthError("protected list contains an invalid serial")
    return frozenset(ps)


def _refuse_if_protected(op, serial, protected_serials):
    """Protected devices are matched on serial only (W03), by exact equality. Any
    authorization naming a protected serial is refused; the only way forward is the
    separate 'unprotect' operation. Fails closed (INV-57): see protected_set."""
    prot = protected_set(protected_serials)
    if op != "unprotect" and serial in prot:
        raise AuthError("device is protected; remove protection first (explicit, logged)")


def dry_run_warnings(protected_serials):
    """Dry run only warns when the protected list is missing (INV-57)."""
    try:
        protected_set(protected_serials)
    except AuthError:
        return ["protected-device list not supplied or invalid: apply will refuse"]
    return []


PROTECTION = re.compile(r"[a-z0-9][a-z0-9-]{2,39}")
ITEM = re.compile(r"[A-Za-z0-9][A-Za-z0-9._:-]{0,63}")


def _check_item(protection, partition_id):
    if not isinstance(protection, str) or not PROTECTION.fullmatch(protection):
        raise AuthError("malformed protection name")
    if not isinstance(partition_id, str) or not ITEM.fullmatch(partition_id):
        raise AuthError("malformed partition id")


def override_phrase(protection, dev_id, serial, partition_id):
    return f"OVERRIDE {protection} {dev_id} {serial} {partition_id}"


def check_override_typed(line, protection, dev_id, serial, partition_id, protected_serials=None):
    """Per-item override of a named protection on ONE partition (INV-13).
    Never blanket, never implied by a mode, never for a protected device
    (the device-level check refuses it), interactive only."""
    _check_device(dev_id, serial)
    _check_item(protection, partition_id)
    _refuse_if_protected("override", serial, protected_serials)
    if not isinstance(line, str) or line != override_phrase(protection, dev_id, serial, partition_id):
        raise AuthError("confirmation text does not match; nothing was changed")
    return True


def read_confirmation(stream):
    """Read one confirmation line from a text stream (INV-08). EOF, a closed
    or broken stream, or an empty line return None, which check_typed refuses.
    Only one trailing newline is removed. Timeouts are the caller's job: on
    timeout, pass None."""
    try:
        line = stream.readline()
    except (ValueError, OSError):
        return None
    if not isinstance(line, str) or line == "":
        return None
    return line[:-1] if line.endswith("\n") else line


def check_typed(line, op, dev_id, serial, protected_serials=None, manifest_digest=None):
    """Interactive confirmation. Exact, case-sensitive, whole-line match.
    Empty input, y/yes, enter, wrong case or extra whitespace all refuse."""
    if not isinstance(op, str) or op not in OPS:
        raise AuthError("unknown operation")
    _check_device(dev_id, serial)
    _refuse_if_protected(op, serial, protected_serials)
    if not isinstance(line, str) or line != expected_phrase(op, dev_id, serial, manifest_digest):
        raise AuthError("confirmation text does not match; nothing was changed")
    return True


def parse_unattended(argv, protected_serials=None):
    """Parse unattended flags. All of them are required; nothing is inferred
    from environment variables or config files. Returns a dict.
    Flags: --unattended --authorize-device=ID --authorize-serial=SN
           --plan-hash=HEX64 [--authorize-op=OP ...]  (op repeatable, no 'all')
           --manifest-digest=HEX64   (exactly when restore-table is authorized)"""
    opts, ops, seen = {}, [], set()
    for a in argv:
        if not isinstance(a, str):
            raise AuthError("arguments must be text")
        if a == "--unattended":
            seen.add("unattended")
            continue
        m = re.fullmatch(r"--(authorize-device|authorize-serial|plan-hash|authorize-op|manifest-digest)=(.*)", a, re.S)
        if not m:
            raise AuthError(f"unrecognized argument: {a!r}")
        k, v = m.group(1), m.group(2)
        if k == "authorize-op":
            if v not in OPS:
                raise AuthError("unknown or wildcard operation")
            ops.append(v)
        else:
            if k in opts:
                raise AuthError(f"--{k} given twice")
            opts[k] = v
    if "unattended" not in seen:
        raise AuthError("--unattended is required for non-interactive authorization")
    for k in ("authorize-device", "authorize-serial", "plan-hash"):
        if k not in opts:
            raise AuthError(f"--{k} is required")
    if not ops:
        raise AuthError("at least one --authorize-op is required")
    _check_device(opts["authorize-device"], opts["authorize-serial"])
    opts["plan-hash"] = _norm_hash(opts["plan-hash"])
    _refuse_if_protected("unattended", opts["authorize-serial"], protected_serials)
    if INTERACTIVE_ONLY.intersection(ops):
        raise AuthError("this operation is interactive only")
    need_md = bool(MANIFEST_OPS.intersection(ops))
    if need_md and "manifest-digest" not in opts:
        raise AuthError("--manifest-digest is required with --authorize-op=restore-table")
    if not need_md and "manifest-digest" in opts:
        raise AuthError("--manifest-digest is only valid with restore-table")
    out = {"device": opts["authorize-device"], "serial": opts["authorize-serial"],
           "plan_hash": opts["plan-hash"], "ops": sorted(set(ops))}
    if need_md:
        out["manifest_digest"] = _norm_hash(opts["manifest-digest"])
    return out


class TokenRegistry:
    """In-memory, single-process issuer. Tokens are random handles, not
    self-contained secrets: validity lives only in this registry, so there is
    nothing to forge and nothing to store. Never written to disk or logs in full."""

    def __init__(self, clock=time.time):
        self._clock = clock
        self._tokens = {}

    def issue(self, op, dev_id, serial, plan_hash, ttl=DEFAULT_TTL, protected_serials=None,
              manifest_digest=None):
        if not isinstance(op, str) or op not in OPS:
            raise AuthError("unknown operation")
        _check_device(dev_id, serial)
        _refuse_if_protected(op, serial, protected_serials)
        md = _manifest(op, manifest_digest)
        if md:
            op = (op, md)     # the token is bound to the op AND the manifest digest
        plan_hash = _norm_hash(plan_hash)
        if isinstance(ttl, bool) or not isinstance(ttl, (int, float)) or not 0 < ttl <= MAX_TTL:
            raise AuthError("ttl out of range")
        return self._issue(op, dev_id, serial, plan_hash, ttl)

    def _issue(self, op, dev_id, serial, plan_hash, ttl):
        plan_hash = _norm_hash(plan_hash)
        if isinstance(ttl, bool) or not isinstance(ttl, (int, float)) or not 0 < ttl <= MAX_TTL:
            raise AuthError("ttl out of range")
        tok = secrets.token_hex(16)
        self._tokens[tok] = dict(op=op, dev=dev_id, serial=serial,
                                 plan=plan_hash, exp=self._clock() + ttl)
        return tok

    def issue_override(self, protection, dev_id, serial, partition_id, plan_hash,
                       ttl=DEFAULT_TTL, protected_serials=None):
        """Override token for exactly one (protection, partition). Issued only
        by the interactive path after check_override_typed."""
        _check_device(dev_id, serial)
        _check_item(protection, partition_id)
        _refuse_if_protected("override", serial, protected_serials)
        return self._issue(("override", protection, partition_id), dev_id, serial, plan_hash, ttl)

    def consume_override(self, tok, protection, dev_id, serial, partition_id, plan_hash):
        return self._consume(tok, ("override", protection, partition_id), dev_id, serial, plan_hash)

    def consume(self, tok, op, dev_id, serial, plan_hash, manifest_digest=None):
        try:
            md = _manifest(op, manifest_digest) if isinstance(op, str) else None
        except AuthError:
            self._tokens.pop(tok, None) if isinstance(tok, str) else None   # a failed attempt burns the token
            raise AuthError("token does not match this operation, device or plan")
        return self._consume(tok, (op, md) if md else op, dev_id, serial, plan_hash)

    def _consume(self, tok, op, dev_id, serial, plan_hash):
        """Single use: a token is removed whether or not it matches, so a
        failed attempt cannot be retried with the same token."""
        try:
            t = self._tokens.pop(tok, None)
        except TypeError:
            t = None
        if t is None:
            raise AuthError("unknown or already used token")
        if self._clock() > t["exp"]:
            raise AuthError("token expired")
        try:
            plan_hash = _norm_hash(plan_hash)
        except AuthError:
            raise AuthError("token does not match this operation, device or plan")
        if (t["op"], t["dev"], t["serial"], t["plan"]) != (op, dev_id, serial, plan_hash):
            raise AuthError("token does not match this operation, device or plan")
        return True

    def revoke_all(self):
        self._tokens.clear()


def plan_hash(canonical_plan_bytes):
    return hashlib.sha256(canonical_plan_bytes).hexdigest()
