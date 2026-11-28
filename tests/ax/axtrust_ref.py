# SPDX-License-Identifier: MIT
"""Reference implementation of the docs/ax/TRUST.md (draft 1, W04 49d51078)
signature file and verification flow, for use by tests/ax/test_axtrust.py.

This is a TEST HELPER written from the spec, not a shipped tool. No ax tool
verifies .sig files yet (axrepo.py does not). When one lands, point the tests'
verify() at it. Needs the `openssl` CLI (Ed25519, -rawin). Stdlib only.
"""
import base64
import binascii
import hashlib
import os
import re
import subprocess

SPKI_PREFIX = bytes.fromhex("302a300506032b6570032100")
HEX64 = re.compile(r"^[0-9a-f]{64}$")
LEVELS = ("strict", "signed", "hash-only")


class TrustError(Exception):
    pass


def have_openssl():
    try:
        subprocess.run(["openssl", "version"], capture_output=True, check=True, timeout=20)
        return True
    except (OSError, subprocess.SubprocessError):
        return False


def _run(args):
    r = subprocess.run(["openssl"] + args, capture_output=True, timeout=30)
    return r


def gen_key(d, name):
    pem = os.path.join(d, name + ".pem")
    pub = os.path.join(d, name + ".pub")
    for args in (["genpkey", "-algorithm", "ed25519", "-out", pem],
                 ["pkey", "-in", pem, "-pubout", "-out", pub]):
        r = _run(args)
        if r.returncode:
            raise TrustError(r.stderr.decode(errors="replace"))
    return pem, pub


def raw_pubkey(pub_pem):
    r = _run(["pkey", "-pubin", "-in", pub_pem, "-outform", "DER"])
    if r.returncode:
        raise TrustError("cannot read public key")
    der = r.stdout
    if len(der) != 44 or not der.startswith(SPKI_PREFIX):
        raise TrustError("not an Ed25519 SPKI key")
    return der[12:]


def keyid(pub_pem):
    return hashlib.sha256(raw_pubkey(pub_pem)).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(65536), b""):
            h.update(b)
    return h.hexdigest()


def make_statement(path, signer, name=None, size=None, sha=None):
    return ("axsig 1\nfile: %s\nsize: %d\nsha256: %s\nsigner: %s\n" % (
        name or os.path.basename(path),
        os.path.getsize(path) if size is None else size,
        sha or sha256_file(path), signer)).encode()


def sign(path, key_pem, pub_pem, workdir, **over):
    st = make_statement(path, over.pop("signer", None) or keyid(pub_pem), **over)
    sf, of = os.path.join(workdir, "st.tmp"), os.path.join(workdir, "sig.tmp")
    with open(sf, "wb") as f:
        f.write(st)
    r = _run(["pkeyutl", "-sign", "-inkey", key_pem, "-rawin", "-in", sf, "-out", of])
    if r.returncode:
        raise TrustError(r.stderr.decode(errors="replace"))
    with open(of, "rb") as f:
        sig = f.read()
    return st.decode() + "signature: " + base64.b64encode(sig).decode() + "\n"


def parse_sig(text):
    """Return (statement_bytes, fields, signature_bytes). Raises TrustError."""
    b = text.encode() if isinstance(text, str) else text
    i = b.rfind(b"signature: ")
    if i < 0 or (i > 0 and b[i - 1:i] != b"\n"):
        raise TrustError("no signature line")
    stmt, tail = b[:i], b[i + len(b"signature: "):]
    try:
        sig = base64.b64decode(tail.strip(), validate=True)
    except (binascii.Error, ValueError):
        raise TrustError("bad base64")
    if len(sig) != 64:
        raise TrustError("signature is not 64 bytes")
    lines = stmt.decode("utf-8", "replace").split("\n")
    if not lines or lines[0] != "axsig 1":
        raise TrustError("unsupported axsig version")
    fields = {}
    for ln in lines[1:]:
        if ln:
            k, _, v = ln.partition(": ")
            fields[k] = v
    for k in ("file", "size", "sha256", "signer"):
        if k not in fields:
            raise TrustError("missing field " + k)
    if not HEX64.match(fields["signer"]):
        raise TrustError("signer is not a key id")  # also blocks path tricks
    return stmt, fields, sig


def verify(sig_text, target, keyring, revoked, workdir):
    """keyring: {keyid: pub_pem_path}. revoked: set of keyids. Returns None on
    success, raises TrustError with a reason otherwise. Never skips on error."""
    stmt, f, sig = parse_sig(sig_text)
    if not f["size"].isdigit() or int(f["size"]) != os.path.getsize(target):
        raise TrustError("size mismatch")
    if f["sha256"] != sha256_file(target):
        raise TrustError("sha256 mismatch")
    kid = f["signer"]
    if kid in revoked:
        raise TrustError("key revoked")
    if kid not in keyring:
        raise TrustError("unknown key")
    if keyid(keyring[kid]) != kid:
        raise TrustError("keyring entry does not match its key id")
    sf, gf = os.path.join(workdir, "v-st.tmp"), os.path.join(workdir, "v-sig.tmp")
    with open(sf, "wb") as fh:
        fh.write(stmt)
    with open(gf, "wb") as fh:
        fh.write(sig)
    r = _run(["pkeyutl", "-verify", "-pubin", "-inkey", keyring[kid], "-rawin",
              "-in", sf, "-sigfile", gf])
    if r.returncode:
        raise TrustError("signature invalid")


def policy_check(level, sig_text, target, keyring, revoked, workdir,
                 pinned=(), allow_unsigned=False):
    """TRUST.md section 4 for a package. sig_text None means unsigned.
    Returns a short result string, or raises TrustError."""
    if level not in LEVELS:
        raise TrustError("unknown trust level")
    if level == "hash-only":
        if not allow_unsigned:
            raise TrustError("hash-only needs allow-unsigned")
        return "hash-only"
    if sig_text is None:
        if level == "strict":
            raise TrustError("signature required")
        return "unsigned-ok"
    if level == "strict":
        _, f, _ = parse_sig(sig_text)
        if f["signer"] not in pinned:
            raise TrustError("signer not pinned for this repo")
    verify(sig_text, target, keyring, revoked, workdir)
    return "verified"


def check_serial(seen, new):
    if new < seen:
        raise TrustError("index serial rollback")
