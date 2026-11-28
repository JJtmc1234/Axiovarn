#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axmeta: AXINFO parser, validator and version comparison for the `ax` package manager.

Implements docs/ax/FORMAT.md (draft 2 (f1611fc8), sections 2, 4, 6 and 7). Python 3 standard library only.

Python API
  AxMetaError(ValueError)     syntax errors from parse_*; messages carry "line N" where known
  Version, parse_version(s), compare_versions(a, b) -> -1/0/1   (a, b: str or Version; FORMAT 6.3)
  Atom(name, op, version), parse_atom(s)   one constraint: "name" or "name OP version",
                                           OP in << <= = >= >> (op/version None when bare)
  parse_alternatives(s) -> [Atom]          "a | b >= 1" (Depends only)
  Atom.matches(version) -> bool            a constraint without revision matches any revision
  Package                                  dataclass, one attribute per AXINFO field (lowercase,
                                           '-' -> '_'); scalars are str, lists are list[str]
                                           (items still in their written form, e.g. "sh | busybox");
                                           Package.from_dict(d), Package.dep_groups(field)
  parse_axinfo(text, strict=True) -> Package   strict: unknown non-X- keys are errors; lenient
                                           keeps them in Package.extra
  load_axinfo(path, strict=True) -> Package
  parse_stanzas(text) -> [dict]            generic stanza reader (AXINFO and INDEX share it)
  parse_index(text) -> Index(header, packages)   REPOSITORY.md 5; Filename/Size/SHA256 and
                                           unknown keys land in Package.extra
  render_index(header, packages), render_stanzas([dict])
  validate(pkg, index=True)                index-stanza rules instead of AXINFO rules
  provide_satisfies(dep, provide), Package.provided()   FORMAT 2.4 Provides rules
  parse_axconfig(text, axfiles_paths=None) -> [ConfigEntry(path, noreplace, managed)]
  render_axinfo(pkg) -> str                canonical (fixed field order, extras sorted by key);
                                           parse_axinfo(render_axinfo(p)) == p
  validate(pkg) -> list[str]               [] exactly when valid; messages start with the AXINFO
                                           field name ("Name: ..."); match by substring only

CLI
  axmeta.py [--lenient] FILE...   validate each AXINFO file; prints "FILE: message" per problem;
                                  exit 0 if all valid, 1 if any problem, 2 on usage error
  axmeta.py --compare A B         print -1, 0 or 1; exit 0 (exit 1 on an invalid version)
"""
import datetime
import re
import sys
from dataclasses import dataclass, field, fields
from typing import List, NamedTuple, Optional

SUPPORTED_FORMAT = 1
ARCHES = ("x86_64", "aarch64", "i686", "any")
CHANNELS = ("stable", "dev")
LIST_FIELDS = ("depends", "recommends", "suggests", "conflicts", "provides",
               "replaces", "breaks", "services")
# canonical order and the AXINFO key for each attribute
KEYS = [
    ("format", "Format"), ("name", "Name"), ("version", "Version"), ("arch", "Arch"),
    ("summary", "Summary"), ("description", "Description"), ("license", "License"),
    ("homepage", "Homepage"), ("maintainer", "Maintainer"), ("packager", "Packager"),
    ("build_date", "BuildDate"), ("installed_size", "InstalledSize"), ("section", "Section"),
    ("depends", "Depends"), ("recommends", "Recommends"), ("suggests", "Suggests"),
    ("conflicts", "Conflicts"), ("provides", "Provides"), ("replaces", "Replaces"),
    ("breaks", "Breaks"), ("services", "Services"), ("requires_reboot", "Requires-Reboot"),
    ("source", "Source"), ("channel", "Channel"),
]
ATTR_BY_KEY = {k: a for a, k in KEYS}
REQUIRED = ("format", "name", "version", "arch", "summary", "license",
            "maintainer", "build_date", "installed_size")

NAME_RE = re.compile(r"^[a-z0-9][a-z0-9+._-]*$")
KEY_RE = re.compile(r"^[A-Z][A-Za-z0-9-]*$")
UP_RE = re.compile(r"^[0-9][A-Za-z0-9.+~_]*$")
REV_RE = re.compile(r"^[A-Za-z0-9.+~_]+$")
ATOM_RE = re.compile(r"^([^\s<>=|]+)\s*(?:(<<|<=|>=|>>|=)\s*([^\s<>=|]+))?$")
INT_RE = re.compile(r"^(0|[1-9][0-9]*)$")
DATE_RE = re.compile(r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")


class AxMetaError(ValueError):
    pass


# ---------------------------------------------------------------- versions

def _isdigit(c: str) -> bool:
    return "0" <= c <= "9"


def _order(c: str) -> int:
    """FORMAT 6.3 character order: ~ lowest, end of prefix, letters, other characters."""
    if c == "~":
        return -1
    if c.isascii() and c.isalpha():
        return ord(c)
    return ord(c) + 256


def _cmp_str(a: str, b: str) -> int:
    """FORMAT 6.3 string rule."""
    i = j = 0
    while i < len(a) or j < len(b):
        while (i < len(a) and not _isdigit(a[i])) or (j < len(b) and not _isdigit(b[j])):
            ca = _order(a[i]) if i < len(a) and not _isdigit(a[i]) else 0
            cb = _order(b[j]) if j < len(b) and not _isdigit(b[j]) else 0
            if ca != cb:
                return -1 if ca < cb else 1
            if i < len(a) and not _isdigit(a[i]):
                i += 1
            if j < len(b) and not _isdigit(b[j]):
                j += 1
        si = i
        while i < len(a) and _isdigit(a[i]):
            i += 1
        sj = j
        while j < len(b) and _isdigit(b[j]):
            j += 1
        na, nb = int(a[si:i] or 0), int(b[sj:j] or 0)
        if na != nb:
            return -1 if na < nb else 1
    return 0


def _key(s: str) -> tuple:
    """Hashable normal form: equal under _cmp_str exactly when keys are equal."""
    toks = [int(t) if t.isdigit() else t for t in re.findall(r"[0-9]+|[^0-9]+", s)]
    while toks and toks[-1] == 0:
        toks.pop()
    return tuple(toks)


class Version:
    """[epoch:]upstream[-revision]; ordering per FORMAT 6.3."""
    __slots__ = ("epoch", "upstream", "revision", "_s")

    def __init__(self, s):
        if isinstance(s, Version):
            s = s._s
        if not isinstance(s, str) or not s or len(s) > 128:
            raise AxMetaError("invalid version: %r" % (s,))
        rest, epoch = s, 0
        if ":" in s:
            e, _, rest = s.partition(":")
            if not INT_RE.match(e):
                raise AxMetaError("invalid epoch in version %r" % s)
            epoch = int(e)
        rev = None
        if "-" in rest:
            rest, _, rev = rest.rpartition("-")
            if not REV_RE.match(rev):
                raise AxMetaError("invalid revision in version %r" % s)
        if not UP_RE.match(rest):
            raise AxMetaError("invalid upstream version in %r" % s)
        self.epoch, self.upstream, self.revision, self._s = epoch, rest, rev, s

    def _cmp(self, o: "Version", with_revision: bool = True) -> int:
        if self.epoch != o.epoch:
            return -1 if self.epoch < o.epoch else 1
        c = _cmp_str(self.upstream, o.upstream)
        if c or not with_revision:
            return c
        return _cmp_str(self.revision or "0", o.revision or "0")

    def __eq__(self, o):
        return isinstance(o, Version) and self._cmp(o) == 0

    def __ne__(self, o):
        return not self == o

    def __lt__(self, o):
        return self._cmp(parse_version(o)) < 0

    def __le__(self, o):
        return self._cmp(parse_version(o)) <= 0

    def __gt__(self, o):
        return self._cmp(parse_version(o)) > 0

    def __ge__(self, o):
        return self._cmp(parse_version(o)) >= 0

    def __hash__(self):
        return hash((self.epoch, _key(self.upstream), _key(self.revision or "0")))

    def __str__(self):
        return self._s

    def __repr__(self):
        return "Version(%r)" % self._s


def parse_version(s) -> Version:
    return s if isinstance(s, Version) else Version(s)


def compare_versions(a, b) -> int:
    return parse_version(a)._cmp(parse_version(b))


# ---------------------------------------------------------------- constraints

class Atom(NamedTuple):
    name: str
    op: Optional[str]
    version: Optional[str]

    def matches(self, version) -> bool:
        """True if `version` satisfies this constraint (always True when bare).
        A constraint version without a revision ignores the revision (FORMAT 2.3)."""
        if self.op is None:
            return True
        want = Version(self.version)
        c = parse_version(version)._cmp(want, with_revision=want.revision is not None)
        return {"<<": c < 0, "<=": c <= 0, "=": c == 0, ">=": c >= 0, ">>": c > 0}[self.op]


Dep = Atom


def parse_atom(s: str) -> Atom:
    m = ATOM_RE.match(s.strip()) if isinstance(s, str) else None
    if not m:
        raise AxMetaError("invalid dependency expression: %r" % (s,))
    name, op, ver = m.groups()
    if not NAME_RE.match(name) or len(name) > 64:
        raise AxMetaError("invalid package name in %r" % s)
    if ver is not None:
        parse_version(ver)
    return Atom(name, op, ver)


parse_dep = parse_atom


def parse_alternatives(s: str) -> List[Atom]:
    parts = [p.strip() for p in s.split("|")]
    if not all(parts):
        raise AxMetaError("empty alternative in %r" % s)
    return [parse_atom(p) for p in parts]


def provide_satisfies(dep: Atom, provide: Atom) -> bool:
    """FORMAT 2.4: does `provide` (bare `x` or `x = ver`) satisfy constraint `dep`?
    Names must be equal. A bare provide satisfies only a bare dep; a versioned provide
    satisfies a bare dep and any versioned dep whose constraint holds."""
    if dep.name != provide.name:
        return False
    if dep.op is None:
        return True
    if provide.version is None:
        return False
    return dep.matches(provide.version)


# ---------------------------------------------------------------- package

@dataclass
class Package:
    format: str = ""
    name: str = ""
    version: str = ""
    arch: str = ""
    summary: str = ""
    description: str = ""
    license: str = ""
    homepage: str = ""
    maintainer: str = ""
    packager: str = ""
    build_date: str = ""
    installed_size: str = ""
    section: str = ""
    depends: List[str] = field(default_factory=list)
    recommends: List[str] = field(default_factory=list)
    suggests: List[str] = field(default_factory=list)
    conflicts: List[str] = field(default_factory=list)
    provides: List[str] = field(default_factory=list)
    replaces: List[str] = field(default_factory=list)
    breaks: List[str] = field(default_factory=list)
    services: List[str] = field(default_factory=list)
    requires_reboot: str = ""
    source: str = ""
    channel: str = ""
    extra: dict = field(default_factory=dict)   # X- keys (and unknown keys when lenient)

    @classmethod
    def from_dict(cls, d: dict) -> "Package":
        """Build from a dict keyed by attribute name (installed_size) or AXINFO key
        (InstalledSize). Unknown keys go to .extra. Ints are stored as str. A list-valued field
        (Depends, Conflicts, ...) must be given as a list or tuple of str: a bare str raises
        AxMetaError (it used to be split into characters). To read the comma separated text form
        use parse_axinfo()."""
        known = {f.name for f in fields(cls)} - {"extra"}
        p = cls()
        for k, v in d.items():
            a = ATTR_BY_KEY.get(k, k)
            if a in known:
                if a in LIST_FIELDS:
                    if isinstance(v, (str, bytes)) or not hasattr(v, "__iter__"):
                        raise AxMetaError("%s: expected a list of strings, got %s %r"
                                          % (a, type(v).__name__, v))
                    v = list(v)
                    if not all(isinstance(i, str) for i in v):
                        raise AxMetaError("%s: list items must be strings: %r" % (a, v))
                    setattr(p, a, v)
                else:
                    setattr(p, a, str(v))
            elif a != "extra":
                p.extra[k] = v
            else:
                p.extra.update(v)
        return p

    def provided(self) -> List[Atom]:
        """Everything this package provides: its own Name = Version plus the Provides list."""
        own = [Atom(self.name, "=", self.version)]
        return own + [parse_atom(i) for i in self.provides]

    def dep_groups(self, fieldname: str) -> List[List[Atom]]:
        """Parse a list field into groups of alternatives (one Atom list per item)."""
        return [parse_alternatives(i) if fieldname == "depends" else [parse_atom(i)]
                for i in getattr(self, fieldname)]


# ---------------------------------------------------------------- AXCONFIG

class ConfigEntry(NamedTuple):
    path: str
    noreplace: bool = True
    managed: str = "none"


def parse_axconfig(text: str, axfiles_paths=None) -> List[ConfigEntry]:
    """Parse the AXCONFIG member (FORMAT 4): `<absolute path> [flag=value ...]`, blank lines and
    # comments allowed. Flags: noreplace=true|false (default true), managed=none|declarative
    (default none). Unknown flags, duplicate paths, relative paths and bad values are errors.
    If axfiles_paths is given, every path must be in it."""
    out, seen = [], set()
    for n, line in enumerate(text.split("\n"), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        words = line.split()
        path, flags = words[0], words[1:]
        if not path.startswith("/") or "\x00" in path:
            raise AxMetaError("AXCONFIG line %d: path must be absolute: %r" % (n, path))
        if path in seen:
            raise AxMetaError("AXCONFIG line %d: duplicate path %s" % (n, path))
        seen.add(path)
        if axfiles_paths is not None and path not in axfiles_paths:
            raise AxMetaError("AXCONFIG line %d: %s is not listed in AXFILES" % (n, path))
        noreplace, managed = True, "none"
        for fl in flags:
            k, sep, v = fl.partition("=")
            if k == "noreplace" and v in ("true", "false"):
                noreplace = v == "true"
            elif k == "managed" and v in ("none", "declarative"):
                managed = v
            else:
                raise AxMetaError("AXCONFIG line %d: unknown or invalid flag %r" % (n, fl))
        out.append(ConfigEntry(path, noreplace, managed))
    return out


# ---------------------------------------------------------------- parse / render

def _split_list(v: str, key: str = "list") -> List[str]:
    if not v.strip():
        return []
    items = [i.strip() for i in v.split(",")]
    if not all(items):
        raise AxMetaError("%s: empty list item in %r" % (key, v))
    return items


def parse_stanzas(text: str) -> List[dict]:
    """Generic `Key: value` stanza reader shared by AXINFO and the repository INDEX.
    Stanzas are separated by blank lines; keys are case sensitive; a line starting with one
    space continues the previous field; `#` lines are comments; duplicate keys in a stanza
    are errors. Returns a list of dicts (str -> str, insertion ordered)."""
    if text.startswith("\ufeff"):
        raise AxMetaError("line 1: BOM not allowed")
    if "\r" in text:
        raise AxMetaError("CR found: AXINFO and INDEX use LF line endings")
    out: List[dict] = []
    cur: Optional[dict] = None
    last = None
    for n, line in enumerate(text.split("\n"), 1):
        if line == "":
            cur = last = None
            continue
        if line.startswith("#"):
            continue
        if line.startswith(" "):
            if cur is None:
                raise AxMetaError("line %d: continuation line before any field" % n)
            cur[last] += "\n" + line[1:].rstrip()
            continue
        key, sep, val = line.partition(":")
        if not sep or not KEY_RE.match(key):
            raise AxMetaError("line %d: expected 'Key: value'" % n)
        if cur is None:
            cur = {}
            out.append(cur)
        if key in cur:
            raise AxMetaError("line %d: duplicate key %s" % (n, key))
        cur[key] = val.strip()
        last = key
    return out


def _package_from_raw(raw: dict, strict: bool) -> Package:
    pkg = Package()
    for key, val in raw.items():
        a = ATTR_BY_KEY.get(key)
        if a is None:
            if key.startswith("X-") or not strict:
                pkg.extra[key] = val
            else:
                raise AxMetaError("unknown key %s (strict mode)" % key)
        elif a in LIST_FIELDS:
            setattr(pkg, a, _split_list(val, key))
        else:
            setattr(pkg, a, val)
    return pkg


def parse_axinfo(text: str, strict: bool = True) -> Package:
    """Parse one AXINFO. A blank line ends the file; anything after it is ignored."""
    head = text.split("\n\n", 1)[0] if "\r" not in text else text
    stanzas = parse_stanzas(head)
    return _package_from_raw(stanzas[0] if stanzas else {}, strict)


class Index(NamedTuple):
    header: dict          # header stanza as str -> str (Index-Format, Repo, Channel, ...)
    packages: List[Package]


INDEX_REPO_FIELDS = ("Filename", "Size", "SHA256")


def parse_index(text: str) -> Index:
    """Parse a repository INDEX (REPOSITORY.md 5): header stanza, then package stanzas.
    Package stanzas become Package objects; Filename, Size, SHA256 and any unknown keys
    (clients ignore them) are kept in Package.extra. Format is not present in an index.
    Errors: bad syntax, missing or unsupported Index-Format, Packages count mismatch."""
    stanzas = parse_stanzas(text)
    if not stanzas:
        raise AxMetaError("INDEX: empty")
    header = stanzas[0]
    f = header.get("Index-Format", "")
    if not INT_RE.match(f):
        raise AxMetaError("INDEX: header: missing or invalid Index-Format")
    if int(f) != SUPPORTED_FORMAT:
        raise AxMetaError("INDEX: unsupported Index-Format %s" % f)
    pkgs = [_package_from_raw(r, strict=False) for r in stanzas[1:]]
    if "Packages" in header and header["Packages"] != str(len(pkgs)):
        raise AxMetaError("INDEX: header says Packages: %s but found %d stanzas"
                          % (header["Packages"], len(pkgs)))
    return Index(header, pkgs)


def render_stanzas(stanzas: List[dict]) -> str:
    """Inverse of parse_stanzas for plain dicts (keys kept in the given order)."""
    return "\n".join("".join(_emit(k, str(v)) + "\n" for k, v in st.items()) for st in stanzas)


def render_index(header: dict, packages: List[Package]) -> str:
    """Canonical INDEX text: header, then package stanzas in the given order (the caller sorts,
    REPOSITORY.md 5). Format is omitted; Filename, Size and SHA256 come from Package.extra."""
    stanzas = [dict(header)]
    for pk in packages:
        d = {}
        for attr, key in KEYS:
            v = getattr(pk, attr)
            if attr == "format" or v in ("", None, []):
                continue
            d[key] = ", ".join(v) if attr in LIST_FIELDS else str(v)
        for k in sorted(pk.extra):
            d[k] = pk.extra[k]
        stanzas.append(d)
    return render_stanzas(stanzas)


def load_axinfo(path, strict: bool = True) -> Package:
    with open(path, encoding="utf-8", newline="") as f:
        return parse_axinfo(f.read(), strict)


def _emit(key: str, val: str) -> str:
    return "%s: %s" % (key, val.replace("\n", "\n "))


def render_axinfo(pkg: Package) -> str:
    out = []
    for attr, key in KEYS:
        v = getattr(pkg, attr)
        if attr in LIST_FIELDS:
            if v:
                out.append(_emit(key, ", ".join(v)))
        elif v != "" and v is not None or attr in REQUIRED:
            out.append(_emit(key, str(v)))
    for k in sorted(pkg.extra):
        out.append(_emit(k, str(pkg.extra[k])))
    return "\n".join(out) + "\n"


# ---------------------------------------------------------------- validate

def validate(pkg: Package, index: bool = False) -> List[str]:
    """Return a list of problems; empty if and only if the package is valid.
    index=True validates an INDEX stanza: Format is not required (and must be absent) and
    Filename, Size, SHA256 are required (REPOSITORY.md 5). The reserved `ax-` name
    prefix (FORMAT 2.2) is NOT checked: axmeta cannot know which repo a package comes from,
    so the client enforces it by repo trust level."""
    p = []
    key = dict((a, k) for a, k in KEYS)
    for a in REQUIRED:
        if index and a == "format":
            continue
        if str(getattr(pkg, a)).strip() == "":
            p.append("%s: missing required field" % key[a])
    f = str(pkg.format)
    if index:
        if f:
            p.append("Format: not allowed in an index stanza (use Index-Format in the header)")
        for k in INDEX_REPO_FIELDS:
            if not str(pkg.extra.get(k, "")).strip():
                p.append("%s: missing required index field" % k)
        if str(pkg.extra.get("Size", "0")) and not INT_RE.match(str(pkg.extra.get("Size", "0"))):
            p.append("Size: not a decimal integer")
        sha = str(pkg.extra.get("SHA256", ""))
        if sha and not re.match(r"^[0-9a-f]{64}$", sha):
            p.append("SHA256: expected 64 lowercase hex digits")
    elif f:
        if not INT_RE.match(f):
            p.append("Format: not an integer: %r" % f)
        elif int(f) != SUPPORTED_FORMAT:
            p.append("Format: unsupported format %s (this tool reads %d)" % (f, SUPPORTED_FORMAT))
    if pkg.name and (not NAME_RE.match(pkg.name) or len(pkg.name) > 64):
        p.append("Name: invalid package name %r" % pkg.name)
    if pkg.version:
        try:
            Version(pkg.version)
        except AxMetaError as e:
            p.append("Version: %s" % e)
    if pkg.arch and pkg.arch not in ARCHES:
        p.append("Arch: unknown architecture %r (expected one of %s)" % (pkg.arch, ", ".join(ARCHES)))
    if "\n" in pkg.summary:
        p.append("Summary: must be a single line")
    if len(pkg.summary) > 120:
        p.append("Summary: longer than 120 characters")
    if pkg.build_date:
        ok = bool(DATE_RE.match(pkg.build_date))
        if ok:
            try:
                datetime.datetime.strptime(pkg.build_date, "%Y-%m-%dT%H:%M:%SZ")
            except ValueError:
                ok = False
        if not ok:
            p.append("BuildDate: expected YYYY-MM-DDTHH:MM:SSZ, got %r" % pkg.build_date)
    if str(pkg.installed_size) and not INT_RE.match(str(pkg.installed_size)):
        p.append("InstalledSize: not a decimal integer: %r" % str(pkg.installed_size))
    if pkg.requires_reboot not in ("", "yes", "no"):
        p.append("Requires-Reboot: expected yes or no, got %r" % pkg.requires_reboot)
    if pkg.channel and pkg.channel not in CHANNELS:
        p.append("Channel: expected stable or dev, got %r" % pkg.channel)
    if pkg.source and not NAME_RE.match(pkg.source):
        p.append("Source: invalid package name %r" % pkg.source)
    for attr in LIST_FIELDS:
        for item in getattr(pkg, attr):
            if attr == "services":
                if not item or any(c.isspace() for c in item):
                    p.append("Services: invalid service name %r" % item)
                continue
            try:
                if attr == "depends":
                    atoms = parse_alternatives(item)
                else:
                    if "|" in item:
                        raise AxMetaError("alternatives are only allowed in Depends: %r" % item)
                    atoms = [parse_atom(item)]
                if attr == "provides":
                    for at in atoms:
                        if at.op not in (None, "="):
                            raise AxMetaError("Provides only allows 'x' or 'x = version': %r" % item)
                elif attr in ("depends", "conflicts", "breaks") and any(at.name == pkg.name for at in atoms):
                    raise AxMetaError("package refers to itself: %r" % item)
            except AxMetaError as e:
                p.append("%s: %s" % (key[attr], e))
    return p


# ---------------------------------------------------------------- CLI

def main(argv) -> int:
    args = argv[1:]
    if args[:1] == ["--compare"]:
        if len(args) != 3:
            print("usage: axmeta.py --compare A B", file=sys.stderr)
            return 2
        try:
            print(compare_versions(args[1], args[2]))
        except AxMetaError as e:
            print("axmeta: %s" % e, file=sys.stderr)
            return 1
        return 0
    strict = True
    if args[:1] == ["--lenient"]:
        strict, args = False, args[1:]
    if not args or any(a.startswith("-") for a in args):
        print("usage: axmeta.py [--lenient] FILE... | --compare A B", file=sys.stderr)
        return 2
    rc = 0
    for path in args:
        try:
            probs = validate(load_axinfo(path, strict))
        except (AxMetaError, OSError, UnicodeDecodeError) as e:
            probs = [str(e)]
        for pr in probs:
            print("%s: %s" % (path, pr))
        rc |= bool(probs)
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
