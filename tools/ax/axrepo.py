#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axrepo: repository index generator and verifier for the `ax` package manager.

Follows docs/ax/REPOSITORY.md draft 3 (W03, 75a5d995) and TRUST.md draft 3
(W04, 978f80b9). Python 3 stdlib plus axmeta.py (W09) and axtrust.py (W04), which must sit next
to this file; signing and verification live in axtrust (openssl CLI required). axmeta: AXINFO and INDEX parsing, rendering, validation and version
comparison all live in axmeta so the format is defined in one place. There is
no fallback: without axmeta, index and verify exit 2.

Index entry = the package's AXINFO fields verbatim (Format and Description
dropped) plus Filename, Size, SHA256. Version is one combined field. Stanzas
sort by Name, Arch, Version descending.

NOT implemented yet: REVOKED / REVOKED.sig (REPOSITORY.md 6a, format still a
proposal), trust levels, key expiry and pinning (planned for axtrust.py, W04).
Signature file names INDEX.sig, INDEX.meta.sig follow REPOSITORY.md.

CLI:
  axrepo.py index  DIR [--repo R] [--channel C] [--arch A] [--serial N]
                   [--generated TS] [--expires TS | --expires-days N]
      Two modes:
      repo mode   DIR holds arch subdirectories (x86_64, aarch64, i686) and
                  optionally any/. Each arch directory gets INDEX and
                  INDEX.meta. Stanzas of DIR/any/*.axpkg are copied into every
                  arch INDEX with Filename "../any/<file>" and counted in
                  Packages. any/ itself gets no INDEX. repo and channel default
                  to the path components DIR=.../<channel>/<repo>.
      arch mode   DIR holds *.axpkg directly (an arch directory, or any
                  directory with --repo/--channel/--arch). No any/ copying.
      Output: LF, UTF-8, atomic writes. --serial defaults to the previous
      INDEX.meta Serial + 1, or 1. TS is YYYY-MM-DDTHH:MM:SSZ; --generated
      defaults to SOURCE_DATE_EPOCH, else now; --expires defaults to
      Generated + 30 days. Same archives give byte identical INDEX apart from
      Generated. Refuses duplicates (same Name and equal version under FORMAT.md 6.3 with
      the same Arch, or as both any and arch-specific; counted per index) and AXINFO that axmeta.validate rejects.
      Prints one "wrote <DIR>/INDEX (N packages) serial S" per index.
  axrepo.py sign DIR --key KEY.pem
      Signs INDEX and INDEX.meta in DIR (an arch directory) as INDEX.sig and
      INDEX.meta.sig (axsig 1, Ed25519 via `openssl pkeyutl`). Prints
      "signed <file> as <keyid16>". The private key is only read.
  axrepo.py verify DIR [--prev-meta FILE] [--pubkey PUB.pem | --keyring KEYS]
                   [--require-sig]
      DIR is an arch directory. Checks: INDEX parses (axmeta.parse_index),
      Packages count (a mismatch is a FAIL line), every stanza passes axmeta.validate(index=True), file
      naming rules, sort order, duplicates, each Filename exists with the
      right Size and SHA256, every *.axpkg in DIR and in ../any is indexed,
      INDEX.meta INDEX-SHA256 / INDEX-Size / Generated / Expires / Serial,
      Serial >= --prev-meta Serial, stanza Arch equals the header Arch (or is
      "any" with Filename exactly "../any/<file>"). With --pubkey or
      --keyring, INDEX.meta.sig then INDEX.sig must verify (statement
      parsed strictly: axsig 1, file, size, sha256, signer in that order;
      signer must match the key; KEYS/revoked/<keyid>.rev denies a signer
      before anything else, also with --pubkey). KEYS holds trusted/<keyid>.pub
      and revoked/<keyid>.rev. With --keyring, REVOKED goes through axtrust.load_revoked (signer rule: a root key
      may revoke any key, other signers only themselves); with only --pubkey it
      is a signature check. --require-sig without a key option fails.
      Without key options, signatures are not checked (hash-only).
      Prints "FAIL <reason>" per problem, then "<DIR>: <n> problem(s)".
  Exit codes: 0 ok; 1 verify found problems (FAIL lines, including a header
      Packages count mismatch); 2 everything else: usage error, DIR not a
      directory, axmeta or axtrust missing, INDEX / INDEX.meta unreadable or
      malformed, and any `index` refusal (duplicate, any-vs-arch conflict,
      invalid AXINFO, Arch in the wrong directory, DIR not shaped
      <channel>/<repo>[/<arch>] without --repo/--channel/--arch). A refused
      `index` run writes nothing. Messages go to stderr.
  Python API: load_index(path, priority=50) -> list of record dicts: lower-case
      AXINFO keys (name, version, arch, summary, license, maintainer,
      builddate, installedsize, ... and x- keys), depends/recommends/suggests/
      conflicts/provides/replaces/breaks/services as lists of atom strings
      ("a | b" alternatives stay inside one atom), filename, size (int),
      sha256, plus repo, channel (header; a stanza's own Channel is kept as
      pkg_channel) and priority. Also build_index_text, build_meta,
      verify_dir, sign_file, verify_sig, main(argv) -> rc. Errors: AxRepoError.
"""
import argparse
import base64
import binascii
import calendar
import functools
import hashlib
import lzma
import os
import re
import subprocess
import sys
import tarfile
import tempfile
import time

EXT = ".axpkg"
INDEX = "INDEX"
META = "INDEX.meta"
REVOKED = "REVOKED"
INDEX_FORMAT = "1"
GENERATOR = "axrepo 0.1"
FILE_RE = re.compile(r"^[a-z0-9._+-]+$")
TS_RE = re.compile(r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
ARCH_DIRS = ("x86_64", "aarch64", "i686")
ANY = "any"
REPO_FIELDS = ("Filename", "Size", "SHA256")


class AxRepoError(Exception):
    pass


def _axmeta():
    """Import W09's axmeta from next to this file. No fallback."""
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        try:
            import axmeta
        finally:
            sys.path.pop(0)
    except ImportError as ex:
        raise AxRepoError("axmeta.py (W09) is required next to axrepo.py and "
                          "was not importable: %s" % ex)
    return axmeta


def vercmp(a, b):
    m = _axmeta()
    try:
        return m.compare_versions(a, b)
    except ValueError as ex:
        raise AxRepoError("bad version in comparison (%r, %r): %s" % (a, b, ex))


def fmt_stanza(pairs):
    return "".join("%s: %s\n" % (k, v.replace("\n", "\n ")) if v else "%s:\n" % k for k, v in pairs)


def _read(path, mode="rb"):
    """Read a whole file and close it (no ResourceWarning)."""
    with open(path, mode, **({"encoding": "utf-8"} if "b" not in mode else {})) as f:
        return f.read()


def parse_stanzas(text):
    m = _axmeta()
    try:
        return m.parse_stanzas(text)
    except ValueError as ex:
        raise AxRepoError(str(ex))


def sort_cmp(a, b):
    """Name ascending, Arch ascending, Version descending (REPOSITORY.md 5)."""
    ka, kb = (a.name, a.arch), (b.name, b.arch)
    if ka != kb:
        return -1 if ka < kb else 1
    return -vercmp(a.version, b.version)


def sort_packages(pkgs):
    return sorted(pkgs, key=functools.cmp_to_key(sort_cmp))


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def ts(t):
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t))


def parse_ts(s):
    if not TS_RE.match(s):
        raise AxRepoError("bad timestamp %r (want YYYY-MM-DDTHH:MM:SSZ)" % s)
    return calendar.timegm(time.strptime(s, "%Y-%m-%dT%H:%M:%SZ"))


def _write_atomic(path, data):
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


# ---------- packages ----------
def read_axinfo_text(path):
    """First member of an .axpkg (tar.xz, FORMAT.md 1.2) must be AXINFO."""
    fn = os.path.basename(path)
    try:
        with tarfile.open(path, "r:xz") as tf:
            m = tf.next()
            if m is None or m.name != "AXINFO" or not m.isfile():
                raise AxRepoError("%s: first member is not AXINFO" % fn)
            if m.size > 1 << 20:
                raise AxRepoError("%s: AXINFO too large" % fn)
            return tf.extractfile(m).read().decode("utf-8")
    except (tarfile.TarError, lzma.LZMAError, EOFError, UnicodeDecodeError) as ex:
        raise AxRepoError("%s: cannot read archive: %s" % (fn, ex))


def package_entry(path, filename=None):
    """axmeta.Package for an archive, with Filename, Size, SHA256 in .extra."""
    m = _axmeta()
    fn = os.path.basename(path)
    if not FILE_RE.match(fn):
        raise AxRepoError("bad file name: %s" % fn)
    try:
        pkg = m.parse_axinfo(read_axinfo_text(path), strict=True)
    except ValueError as ex:
        raise AxRepoError("%s: %s" % (fn, ex))
    probs = m.validate(pkg)
    if probs:
        raise AxRepoError("%s: invalid AXINFO: %s" % (fn, "; ".join(probs)))
    pkg.format = ""  # an index stanza has no Format (header has Index-Format)
    pkg.description = ""  # omitted from the index; Summary is kept
    pkg.extra = dict(pkg.extra)
    pkg.extra["Filename"] = filename or fn
    pkg.extra["Size"] = str(os.path.getsize(path))
    pkg.extra["SHA256"] = sha256_file(path)
    return pkg


def scan(d, prefix=""):
    out = []
    for fn in sorted(os.listdir(d)):
        p = os.path.join(d, fn)
        if fn.endswith(EXT) and os.path.isfile(p):
            out.append(package_entry(p, prefix + fn))
    return out


def conflict(a, b):
    """Why two stanzas may not share one index, or None (FORMAT.md 2.6, REPOSITORY.md 5).

    Same Name and equal version (FORMAT.md 6.3) is refused when the Arch is the
    same, or when one is `any` and the other arch-specific."""
    if a.name != b.name or vercmp(a.version, b.version) != 0:
        return None
    if a.arch == b.arch:
        return "duplicate"
    if ANY in (a.arch, b.arch):
        return "same Name and version as both any and arch-specific"
    return None


def check_duplicates(pkgs):
    for i, a in enumerate(pkgs):
        for b in pkgs[:i]:
            why = conflict(a, b)
            if why:
                raise AxRepoError("%s: %s %s (%s and %s)" % (
                    why, a.name, a.version, b.extra["Filename"], a.extra["Filename"]))


# ---------- reading an index ----------
def _parse_index(text):
    m = _axmeta()
    try:
        return m.parse_index(text)
    except ValueError as ex:
        raise AxRepoError(str(ex))


def load_index(path, priority=50):
    """Parse an INDEX file into record dicts for the resolver (see docstring)."""
    m = _axmeta()
    with open(path, encoding="utf-8") as f:
        idx = _parse_index(f.read())
    out = []
    for pk in idx.packages:
        r = {"repo": idx.header.get("Repo", ""), "channel": idx.header.get("Channel", ""),
             "priority": priority}
        for attr, key in m.KEYS:
            v = getattr(pk, attr)
            if attr == "format":
                continue
            if attr in m.LIST_FIELDS:
                r[key.lower()] = list(v)
            elif v:
                r["pkg_channel" if attr == "channel" else key.lower()] = v
        for k, v in pk.extra.items():
            r[k.lower()] = v
        try:
            r["size"] = int(r.get("size", "0"))
        except ValueError:
            raise AxRepoError("bad Size for %s" % pk.name)
        out.append(r)
    return out


# ---------- generation ----------
def build_index_text(pkgs, repo, channel, arch, generated):
    check_duplicates(pkgs)
    header = {"Index-Format": INDEX_FORMAT, "Repo": repo, "Channel": channel, "Arch": arch,
              "Generated": generated, "Generator": GENERATOR, "Packages": str(len(pkgs))}
    return _axmeta().render_index(header, sort_packages(pkgs))


def build_meta(index_bytes, generated, expires, serial, revoked_serial=None):
    rs = [] if revoked_serial is None else [("Revoked-Serial", str(revoked_serial))]
    return fmt_stanza([("Index-Format", INDEX_FORMAT), ("Generated", generated),
                       ("Expires", expires), ("Serial", str(serial))] + rs + [
                       ("INDEX-SHA256", hashlib.sha256(index_bytes).hexdigest()),
                       ("INDEX-Size", str(len(index_bytes)))])


def _next_serial(d, serial):
    if serial is not None:
        return serial
    mp = os.path.join(d, META)
    if not os.path.isfile(mp):
        return 1
    try:
        return int(parse_stanzas(_read(mp, "r"))[0]["Serial"]) + 1
    except (KeyError, ValueError, IndexError, OSError, AxRepoError):
        raise AxRepoError("existing %s unreadable; pass --serial" % mp)


def _write_one(d, pkgs, repo, channel, arch, generated, expires, serial):
    text = build_index_text(pkgs, repo, channel, arch, generated)
    data = text.encode("utf-8")
    serial = _next_serial(d, serial)
    _write_atomic(os.path.join(d, INDEX), data)
    rv, rserial = os.path.join(d, REVOKED), None
    if os.path.isfile(rv):  # REPOSITORY.md 6a: optional Revoked-Serial
        t = _axtrust()
        try:
            rserial = t.parse_revoked(_read(rv)).serial
        except t.TrustError as ex:
            raise AxRepoError("%s: %s" % (rv, ex))
    _write_atomic(os.path.join(d, META),
                  build_meta(data, generated, expires, serial, rserial).encode())
    print("wrote %s (%d packages) serial %d" % (os.path.join(d, INDEX), len(pkgs), serial))


def cmd_index(a):
    d = os.path.abspath(a.dir)
    parts = d.split(os.sep)
    if a.generated:
        gen_t = parse_ts(a.generated)
    elif os.environ.get("SOURCE_DATE_EPOCH", "").isdigit():
        gen_t = int(os.environ["SOURCE_DATE_EPOCH"])
    else:
        gen_t = int(time.time())
    generated = ts(gen_t)
    expires = a.expires or ts(gen_t + 86400 * a.expires_days)
    parse_ts(expires)
    arches = [x for x in ARCH_DIRS if os.path.isdir(os.path.join(d, x))]
    CH = ("stable", "dev")
    if arches:  # repo mode: DIR = .../<channel>/<repo>
        repo = a.repo or parts[-1]
        channel = a.channel or (parts[-2] if len(parts) > 1 and parts[-2] in CH else "")
        if not (repo and channel):
            raise AxRepoError("%s is not <channel>/<repo>: give --repo and --channel" % a.dir)
        anydir = os.path.join(d, ANY)
        any_pkgs = scan(anydir, "../any/") if os.path.isdir(anydir) else []
        for p in any_pkgs:
            if p.arch != ANY:
                raise AxRepoError("%s in any/ has Arch %s, want any" % (p.extra["Filename"], p.arch))
        jobs = []  # validate every arch before writing anything
        for ar in arches:
            ad = os.path.join(d, ar)
            pk = scan(ad)
            for p in pk:
                if p.arch != ar:
                    raise AxRepoError("%s: Arch %s does not belong in %s/ (Arch any goes in any/)"
                                      % (p.extra["Filename"], p.arch, ar))
            build_index_text(pk + any_pkgs, repo, channel, ar, generated)  # duplicate check
            jobs.append((ad, pk + any_pkgs, ar))
        for ad, pk, ar in jobs:
            _write_one(ad, pk, repo, channel, ar, generated, expires, a.serial)
        return 0
    # arch mode: DIR = .../<channel>/<repo>/<arch>; defaults only when the path has that shape
    shaped = len(parts) > 3 and parts[-1] in ARCH_DIRS and parts[-3] in CH
    arch = a.arch or (parts[-1] if shaped else "")
    repo = a.repo or (parts[-2] if shaped else "")
    channel = a.channel or (parts[-3] if shaped else "")
    if not (repo and channel and arch):
        raise AxRepoError("%s is not <channel>/<repo>/<arch>: give --repo, --channel and --arch" % a.dir)
    _write_one(d, scan(d), repo, channel, arch, generated, expires, a.serial)
    return 0


# ---------- signatures: all in axtrust (W04), no local copy ----------
def _axtrust():
    """Import W04's axtrust from next to this file. No fallback."""
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        try:
            import axtrust
        finally:
            sys.path.pop(0)
    except ImportError as ex:
        raise AxRepoError("axtrust.py (W04) is required next to axrepo.py and "
                          "was not importable: %s" % ex)
    return axtrust


def sign_file(path, key_pem):
    """Write <path>.sig (axsig 1, Ed25519). Returns the signer keyid."""
    t = _axtrust()
    try:
        return t.sign_file(path, key_pem)
    except t.TrustError as ex:
        raise AxRepoError(str(ex))
    except OSError as ex:
        raise AxRepoError("cannot sign %s: %s" % (path, ex))


def raw_pubkey(path, private=False):
    return _axtrust().raw_pubkey(path, private=private)


def keyid(raw):
    return _axtrust().keyid(raw)


def verify_sig(path, pub_pem=None, keys_dir=None):
    """Problems (list of str) for path + '.sig' via axtrust.verify_file.
    keys_dir is a KEYS directory (trusted/, revoked/). Never skips on error."""
    t = _axtrust()
    name = os.path.basename(path)
    try:
        t.verify_file(path, keyring=t.Keyring(keys_dir) if keys_dir else None, pubkey=pub_pem)
    except t.TrustError as ex:
        return ["%s.sig: %s" % (name, ex)]
    except OSError as ex:
        return ["%s.sig: %s" % (name, ex)]
    return []


# ---------- verification ----------
def verify_dir(d, prev_meta=None, pubkey=None, keyring=None, require_sig=False):
    m = _axmeta()
    errs = []
    ip, mp = os.path.join(d, INDEX), os.path.join(d, META)
    try:
        with open(ip, "rb") as f:
            raw = f.read()
        with open(mp, encoding="utf-8") as f:
            meta = parse_stanzas(f.read())[0]
        text = raw.decode("utf-8")
        sts = parse_stanzas(text)
        declared = sts[0].get("Packages") if sts else None
        if declared is not None and declared != str(len(sts) - 1):
            errs.append("header Packages: %s but %d stanzas" % (declared, len(sts) - 1))
            text = re.sub(r"(?m)^Packages: .*$", "Packages: %d" % (len(sts) - 1), text, count=1)
        idx = _parse_index(text)
    except (OSError, UnicodeDecodeError, IndexError) as ex:
        raise AxRepoError("cannot read %s or %s: %s" % (INDEX, META, ex))
    head, pk = idx.header, idx.packages
    if b"\t" in raw:
        errs.append("INDEX contains a tab")
    t = _axtrust()
    try:
        meta = t.parse_meta(_read(mp, "r"))
    except t.TrustError as ex:
        errs.append("INDEX.meta: %s" % ex)
        meta = {}
    else:
        try:
            t.check_index_hash(meta, ip)
        except t.TrustError as ex:
            errs.append("INDEX.meta: %s" % ex)
        if meta.get("INDEX-Size") != str(len(raw)):
            errs.append("INDEX.meta INDEX-Size mismatch")
        if not TS_RE.match(meta.get("Generated", "")):
            errs.append("INDEX.meta bad Generated")
        if prev_meta:
            try:
                prev = t.parse_meta(_read(prev_meta, "r"))
                t.check_meta(meta, stored_serial=int(prev["Serial"]), on_expired="warn")
            except t.TrustError as ex:
                errs.append("INDEX.meta: %s" % ex)
            except (OSError, KeyError) as ex:
                raise AxRepoError("cannot read --prev-meta: %s" % ex)
    rv = os.path.join(d, REVOKED)
    if os.path.isfile(rv):
        try:
            rserial = t.parse_revoked(_read(rv)).serial
            if meta and meta.get("Revoked-Serial") != str(rserial):
                errs.append("INDEX.meta Revoked-Serial %s differs from %s Serial %d"
                            % (meta.get("Revoked-Serial"), REVOKED, rserial))
        except t.TrustError as ex:
            errs.append("%s: %s" % (REVOKED, ex))
    elif meta.get("Revoked-Serial"):
        errs.append("INDEX.meta has Revoked-Serial but there is no %s" % REVOKED)
    seen, anydir = set(), os.path.join(d, "..", ANY)
    for i, p in enumerate(pk):
        fn = str(p.extra.get("Filename", ""))
        for pr in m.validate(p, index=True):
            errs.append("stanza %d (%s): %s" % (i + 1, p.name or "?", pr))
        if not fn:
            continue
        if p.arch == ANY:
            ok = fn.startswith("../any/") and FILE_RE.match(fn[7:]) and ".." not in fn[7:]
            path = os.path.join(anydir, fn[7:]) if ok else None
            base = fn[7:] if ok else fn
        else:
            ok = bool(FILE_RE.match(fn)) and ".." not in fn
            path = os.path.join(d, fn) if ok else None
            base = fn
            if p.arch != head.get("Arch"):
                errs.append("%s: stanza Arch %s differs from header Arch %s" % (fn, p.arch, head.get("Arch")))
        if not ok:
            errs.append("bad Filename in index: %r" % fn)
            continue
        if not base.endswith(EXT):
            errs.append("Filename lacks %s: %s" % (EXT, fn))
        seen.add(fn)
        if not os.path.isfile(path):
            errs.append("missing: %s" % fn)
            continue
        if str(os.path.getsize(path)) != str(p.extra.get("Size")):
            errs.append("size mismatch: %s" % fn)
        if sha256_file(path) != p.extra.get("SHA256"):
            errs.append("sha256 mismatch: %s" % fn)
    try:
        for i, a in enumerate(pk):
            for b in pk[:i]:
                why = conflict(a, b)
                if why:
                    errs.append("%s: %s %s" % (why, a.name, a.version))
        for a, b in zip(pk, pk[1:]):
            if sort_cmp(a, b) > 0:
                errs.append("not sorted: %s %s before %s %s" % (a.name, a.version, b.name, b.version))
    except AxRepoError as ex:
        errs.append(str(ex))
    for base, prefix in ((d, ""), (anydir, "../any/")):
        if not os.path.isdir(base):
            continue
        for fn in sorted(os.listdir(base)):
            if fn.endswith(EXT) and prefix + fn not in seen:
                errs.append("not in index: %s%s" % (prefix, fn))
            elif prefix == "" and not FILE_RE.match(fn) and fn not in (
                    INDEX, META, INDEX + ".sig", META + ".sig", "REVOKED", "REVOKED.sig"):
                errs.append("bad file name in directory: %r" % fn)
    if pubkey or keyring or require_sig:
        if not (pubkey or keyring):
            errs.append("--require-sig needs --pubkey or --keyring")
        else:
            for n in (META, INDEX):  # TRUST.md: INDEX.meta.sig first
                errs += verify_sig(os.path.join(d, n), pubkey, keyring)
            if os.path.isfile(rv):
                if keyring:
                    # signature plus signer rule: root may revoke any key, others only themselves
                    try:
                        t.load_revoked(rv, t.Keyring(keyring))
                    except t.TrustError as ex:
                        errs.append("%s.sig: %s" % (REVOKED, ex))
                    except OSError as ex:
                        errs.append("%s.sig: %s" % (REVOKED, ex))
                else:  # explicit --pubkey: no key roles known, signature only
                    errs += verify_sig(rv, pubkey, None)
    return errs


def main(argv=None):
    ap = argparse.ArgumentParser(prog="axrepo")
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("index")
    a.add_argument("dir")
    a.add_argument("--repo")
    a.add_argument("--channel")
    a.add_argument("--arch")
    a.add_argument("--serial", type=int)
    a.add_argument("--generated")
    a.add_argument("--expires")
    a.add_argument("--expires-days", type=int, default=30)
    v = sub.add_parser("verify")
    v.add_argument("dir")
    v.add_argument("--prev-meta")
    v.add_argument("--pubkey")
    v.add_argument("--keyring")
    v.add_argument("--require-sig", action="store_true")
    g = sub.add_parser("sign")
    g.add_argument("dir")
    g.add_argument("--key", required=True)
    args = ap.parse_args(argv)
    if not os.path.isdir(args.dir):
        print("axrepo: not a directory: %s" % args.dir, file=sys.stderr)
        return 2
    try:
        _axtrust()
        if args.cmd in ("index", "verify"):
            _axmeta()
        if args.cmd == "index":
            return cmd_index(args)
        if args.cmd == "sign":
            names = [INDEX, META] + ([REVOKED] if os.path.isfile(os.path.join(args.dir, REVOKED)) else [])
            for n in names:
                print("signed %s as %s" % (n, sign_file(os.path.join(args.dir, n), args.key)[:16]))
            return 0
        errs = verify_dir(args.dir, args.prev_meta, args.pubkey, args.keyring, args.require_sig)
    except AxRepoError as ex:
        print("axrepo: %s" % ex, file=sys.stderr)
        return 2
    for e in errs:
        print("FAIL " + e)
    print("%s: %d problem(s)" % (args.dir, len(errs)))
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main())
