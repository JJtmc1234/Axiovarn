#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axresolve: dependency resolver prototype for the Axiovarn `ax` package manager.

Handles depends, conflicts, provides, version pins, repo priority and channels.
Python 3 stdlib only. Semantics: docs/ax/RESOLVER.md. Requires axmeta
(same directory); there is no fallback, a missing import is a hard error.

Package records are dicts (or objects) with: name, version, repo, channel,
depends, conflicts, provides, replaces (lists of atom strings), optional priority.

Python API:
    resolve(requests, available, installed=(), pins=None, channels=("stable",), ignore_pins=()) -> Plan
        requests   list of atoms to install, e.g. ["app", "lib>=1.0"]
        available  list of package records from the repo index
        installed  list of currently installed records
        pins       {name: pin | [pins]}: "=1.2", ">=1,<<2", "hold", "repo=core", "channel=stable"
        channels   extra filter on record channel; None disables it
        ignore_pins names whose pins are skipped (ax install --ignore-pin)
    Plan has .install, .remove, .upgrade (lists of records) and .warnings (strings).
    ResolveError (Exception) has .code (E_PIN, E_RESOLVE, E_CONFIG) and .reason (pin, unsat, conflict, syntax), per LOGGING.md (35004309).

CLI:  axresolve.py INDEX ATOM... [--dev]
    INDEX       stanza INDEX file (REPOSITORY.md), read with load_index (axmeta.parse_index).
    ATOM...     atoms to install; each may hold alternatives, e.g. "sh | busybox".
    --dev       allow the dev channel in addition to stable.
    stdout: Plan(install=[...], remove=[...], upgrade=[...]); exit 0.
    Unresolvable: "error: <CODE>: <reason>" on stderr, exit 1. Bad usage, unreadable INDEX or invalid atom: exit 2.

Atom syntax (FORMAT.md 2.3): "name" or "name OP version", OP in << <= = >= >>
Alternatives "a | b".
Provides entries may carry a version: "virt = 2.0".
Version is the single combined field of FORMAT.md 6. Index loading is load_index here,
which calls axmeta.parse_index (records carry repo, channel and priority); version rules and atoms are axmeta's.
"""
import functools
import sys

import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from axmeta import AxMetaError, compare_versions, parse_alternatives, parse_atom, provide_satisfies  # noqa: E402
from axmeta import parse_index  # noqa: E402


class ResolveError(Exception):
    """Unsatisfiable request or bad pin. LOGGING.md codes and error.reason:
    E_PIN/pin, E_RESOLVE/unsat, E_RESOLVE/conflict, E_CONFIG/syntax."""

    def __init__(self, msg, code="E_RESOLVE", reason="unsat"):
        Exception.__init__(self, msg)
        self.code, self.reason = code, reason


def _get(p, k, d=()):
    return (p.get(k, d) if isinstance(p, dict) else getattr(p, k, d)) or d


def _provides(p):
    """Atoms provided by p: its own Name = Version, then its Provides list."""
    yield parse_atom("%s = %s" % (_get(p, "name", None), _get(p, "version", None)))
    for s in _get(p, "provides"):
        yield parse_atom(s)


def _matches(p, atom):
    """True if package p satisfies Atom `atom` (FORMAT.md 2.3 / 2.4, axmeta rule)."""
    return any(provide_satisfies(atom, pa) for pa in _provides(p))


def _key(p):
    return _get(p, "name", None), _get(p, "version", None)


def _conflict(a, b):
    """True if a and b cannot be installed together."""
    if _key(a) == _key(b):
        return False
    if _get(a, "name", None) == _get(b, "name", None):
        return True  # two versions of one package
    return any(_matches(y, parse_atom(c)) for x, y in ((a, b), (b, a)) for c in _get(x, "conflicts"))


class Plan:
    def __init__(self, install, remove, upgrade, warnings=()):
        self.install, self.remove, self.upgrade = install, remove, upgrade
        self.warnings = list(warnings)

    def __repr__(self):
        f = lambda l: [_get(p, "name", None) + "-" + _get(p, "version", None) for p in l]
        return "Plan(install=%r, remove=%r, upgrade=%r)" % (f(self.install), f(self.remove), f(self.upgrade))


def parse_pin(spec):
    """Parse one pin (docs/ax/RESOLVER.md section 3) into (text, test).

    test(record, installed_record_or_None) -> bool. Kinds: "=V", ranges
    ">=1,<<2" (comma = AND; a bare "<" or ">" is an E_CONFIG error),
    "hold", "repo=NAME", "channel=NAME".
    """
    spec = spec.strip()
    if spec == "hold":
        return spec, lambda p, inst: inst is None or _key(p) == _key(inst)
    if spec.startswith("repo="):
        want = spec[5:]
        return spec, lambda p, inst: _get(p, "repo", "") == want
    if spec.startswith("channel="):
        want = spec[8:]
        return spec, lambda p, inst: (_get(p, "channel", "") or "stable") == want
    tests = []
    for part in spec.split(","):
        part = part.strip()
        if part[:1] not in "<>=" or part[:2] in ("<", ">") or (part[:1] in "<>" and part[:2] not in ("<<", "<=", ">>", ">=")):
            raise ResolveError("bad pin %r (CONFIG-SNAPSHOTS.md 2.2)" % spec, "E_CONFIG", "syntax")
        try:
            tests.append(parse_atom("x " + part))
        except AxMetaError as e:
            raise ResolveError("bad pin %r: %s" % (spec, e), "E_CONFIG", "syntax")
    return spec, lambda p, inst: all(t.matches(_get(p, "version", None)) for t in tests)


def _atom_str(a):
    return a.name if a.op is None else "%s %s %s" % (a.name, a.op, a.version)


def resolve(requests, available, installed=(), pins=None, channels=("stable",), ignore_pins=(), arch=None):
    """Resolve requests against `available`; return a Plan or raise ResolveError.

    Semantics are specified in docs/ax/RESOLVER.md. Summary:
    requests    atoms, each may hold alternatives ("sh | busybox >= 1").
    available   records of the enabled sources (dicts: name, version, repo,
                channel, priority, depends/conflicts/provides/replaces).
    installed   records currently installed.
    pins        {name: pin or [pins]}, pins as in parse_pin; multiple are ANDed.
    channels    extra filter on record channel; None disables it.
    ignore_pins names whose pins are ignored (ax install --ignore-pin).
    arch        host architecture: only records with that Arch or "any" are
                candidates (FORMAT.md 2.6); None disables the filter.
    Candidate order: already installed, exact name, higher priority, name,
    newer version. Pins are hard constraints and are never relaxed.
    Plan.warnings lists non-fatal pin problems.
    """
    ignore = set(ignore_pins)
    parsed = {}
    for n, v in (pins or {}).items():
        if n not in ignore:
            parsed[n] = [parse_pin(x) for x in ([v] if isinstance(v, str) else v)]
    installed = list(installed)
    inst_keys = {_key(i) for i in installed}
    inst_by_name = {_get(p, "name", None): p for p in installed}
    warnings = []

    def pin_fail(p):
        """Text of the first pin that rejects p, or None."""
        n = _get(p, "name", None)
        for text, test in parsed.get(n, ()):
            if not test(p, inst_by_name.get(n)):
                return "%s  %s" % (n, text)
        return None

    def chan_ok(p):
        if channels is None or (_get(p, "channel", "") or "stable") in channels:
            return True
        # an explicit pin (=V or channel=) is the owner's decision: it wins over
        # the channels filter (REPOSITORY.md 8)
        return any(t.startswith(("channel=", "=")) for t, _ in parsed.get(_get(p, "name", None), ()))

    def arch_ok(p):
        a = _get(p, "arch", "")
        return arch is None or not a or a in (arch, "any")

    excluded = {}  # atom name -> pin line that removed candidates

    def candidates(alt):
        out = []
        for p in available:
            if not chan_ok(p) or not arch_ok(p) or not _matches(p, alt):
                continue
            bad = pin_fail(p)
            if bad:
                excluded.setdefault(alt.name, bad)
                continue
            out.append(p)

        def cmp(a, b):
            ai, bi = _key(a) in inst_keys, _key(b) in inst_keys
            if ai != bi:
                return -1 if ai else 1
            an, bn = _get(a, "name", None) == alt.name, _get(b, "name", None) == alt.name
            if an != bn:
                return -1 if an else 1
            pa, pb = _get(a, "priority", 100), _get(b, "priority", 100)
            if pa != pb:
                return -1 if pa > pb else 1
            na, nb = _get(a, "name", ""), _get(b, "name", "")
            if na != nb:
                return -1 if na < nb else 1
            return -compare_versions(_get(a, "version", None), _get(b, "version", None))
        return sorted(out, key=functools.cmp_to_key(cmp))

    base = {}
    for p in installed:
        n = _get(p, "name", None)
        bad = pin_fail(p)
        if bad:
            warnings.append("installed %s-%s does not satisfy its pin (%s); left alone" % (n, _get(p, "version", None), bad))
        base[n] = p
    for n, pl in parsed.items():
        if n not in inst_by_name and any(t == "hold" for t, _ in pl):
            warnings.append("pin %s  hold has no effect: not installed" % n)

    def pinned(n):
        return n in parsed

    errors = []

    def search(selected, todo):
        if not todo:
            return selected
        alts, why = todo[0]
        rest = todo[1:]
        if any(_matches(p, a) for a in alts for p in selected.values()):
            return search(selected, rest)
        any_cand = False
        for alt in alts:
            for c in candidates(alt):
                any_cand = True
                n, v = _key(c)
                clash = [p for p in selected.values() if _conflict(c, p)]
                # An installed package may be displaced: same name means an upgrade
                # or downgrade to c, which already passed c's own pins (candidates
                # are pin-filtered, so `hold` leaves nothing to displace). A
                # different installed package that is pinned is never displaced,
                # and neither is anything chosen earlier in this resolution.
                blocked = [p for p in clash
                           if base.get(_get(p, "name", None)) is not p
                           or (pinned(_get(p, "name", None)) and _get(p, "name", None) != n)]
                if blocked:
                    b = blocked[0]
                    bn = _get(b, "name", None)
                    if pinned(bn) and base.get(bn) is b:
                        errors.append(("E_PIN", "pin", "%s-%s conflicts with %s-%s, which is pinned (%s  %s)" % (
                            n, v, bn, _get(b, "version", None), bn, parsed[bn][0][0])))
                    else:
                        errors.append(("E_RESOLVE", "conflict", "%s-%s conflicts with %s-%s" % (n, v, bn, _get(b, "version", None))))
                    continue
                new = {k: p for k, p in selected.items() if p not in clash}
                new[n] = c
                deps = [(parse_alternatives(d), "%s-%s" % (n, v)) for d in _get(c, "depends")]
                r = search(new, deps + rest)
                if r is not None:
                    return r
        if not any_cand:
            h = _hint(alts)
            pin = "excluded by pin" in h
            errors.append(("E_PIN" if pin else "E_RESOLVE", "pin" if pin else "unsat",
                           "nothing provides %s (needed by %s)%s" % (" | ".join(_atom_str(a) for a in alts), why, h)))
        return None

    def _hint(alts):
        names = {a.name for a in alts}
        for nm in sorted(names):
            if nm in excluded:
                return " (excluded by pin: %s; edit or remove that line, ax never relaxes a pin)" % excluded[nm]
        other = [p for p in available if any(pa.name in names for pa in _provides(p))]
        if other and all(not chan_ok(p) for p in other):
            return " (exists only in channel %s)" % ",".join(sorted({_get(p, 'channel', 'stable') or 'stable' for p in other}))
        if other:
            return " (versions exist but none satisfy the constraint)"
        return ""

    result = search(dict(base), [(parse_alternatives(r), "request") for r in requests])
    if result is None:
        code, reason, msg = errors[-1] if errors else ("E_RESOLVE", "unsat", "unresolvable request")
        raise ResolveError(msg, code, reason)

    install, upgrade = [], []
    for n, p in result.items():
        if _key(p) in inst_keys:
            continue
        (upgrade if n in inst_by_name else install).append(p)
    up_names = {_get(q, "name", None) for q in upgrade}
    kept = {_key(q) for q in result.values()}
    remove = [p for p in installed if _key(p) not in kept and _get(p, "name", None) not in up_names]
    return Plan(install, remove, upgrade, warnings)


def load_index(path, priority=50):
    """Load a repository INDEX via axmeta.parse_index (the single index parser).

    Returns record dicts: the package's AXINFO fields, plus repo and channel
    from the header (a stanza's own Channel is only advisory, REPOSITORY.md 5),
    priority (callers pass 100 for official sources) and the repo fields
    filename, size, sha256. Raises AxMetaError on a malformed or headerless index.
    """
    with open(path, encoding="utf-8") as f:
        idx = parse_index(f.read())
    out = []
    for pk in idx.packages:
        r = {k: getattr(pk, k) for k in ("name", "version", "arch", "depends", "conflicts", "provides", "replaces", "summary")}
        r["repo"] = idx.header.get("Repo", "")
        r["channel"] = idx.header.get("Channel", "") or "stable"
        r["priority"] = priority
        r["pkg_channel"] = pk.channel
        for k, v in pk.extra.items():
            r[k.lower().replace("-", "_")] = v
        out.append(r)
    return out


def _main(argv):
    if len(argv) < 3:
        print("usage: axresolve.py INDEX ATOM... [--dev]", file=sys.stderr)
        return 2
    chans = ("stable", "dev") if "--dev" in argv else ("stable",)
    reqs = [a for a in argv[2:] if not a.startswith("--")]
    try:
        avail = load_index(argv[1])
    except (OSError, ValueError) as e:  # AxMetaError is a ValueError
        print("error: %s" % e, file=sys.stderr)
        return 2
    try:
        print(resolve(reqs, avail, channels=chans))
    except ResolveError as e:
        print("error: %s: %s" % (e.code, e), file=sys.stderr)
        return 1
    except AxMetaError as e:
        print("error: %s" % e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(_main(sys.argv))
