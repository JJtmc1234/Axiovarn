#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axconfig - Prometheus/Axiovarn Kconfig-subset parser and evaluator.

Original, stdlib-only. Supported Kconfig subset:
  mainmenu "t"; config/menuconfig NAME; bool|int|hex|string ["prompt"] [if C];
  def_bool/def_int/def_hex/def_string V [if C]; prompt "t" [if C];
  default V [if C]; depends on E; select NAME [if C]; range LO HI [if C];
  help (indent-delimited); comment "t"; menu "t" ... endmenu [with depends on];
  if E ... endif; source "relative/path" (globs ok, sorted; no match is fine; no '..').
Expressions: y n NAME "str" 123 0xFF ! && || = != ( ).
NOT supported (clear error): tristate, choice, imply, option, visible if, ...

Public API (stable; used by axmenuconfig.py and genconfig.py):
  kc = parse("Kconfig")             -> Kconfig   (kc.syms, kc.root Node tree, kc.mainmenu)
  cfg = Config(kc)                  -> Config    (resolved values)
  cfg.load(path) / cfg.load_defconfig(path)
  cfg.get(name) -> 'y'|'n'|int|str ; cfg.get_raw(name) -> str as written to .config
  cfg.visible(name) -> bool ; cfg.selected(name) -> bool ; cfg.set(name, value)
  cfg.write(path) ; cfg.write_defconfig(path) ; cfg.items() -> [(name, value)]
  cfg.unset(name) ; cfg.modified (True after set/unset, False after load/write)
  cfg.warnings -> [str] problems found by load() (bad/out-of-range/duplicate values, ...)
  cfg.select_warnings() -> [str] selects that override an unmet "depends on"
  kc.warnings -> [str] static findings (dependency/select cycles)
  UI iteration, menu order: cfg.entries(show_all=False) -> [Entry]
    Entry fields: kind ("menu"|"symbol"|"comment"), depth (0 = top level), name (symbol
    name without CONFIG_, else None), type, prompt, title (menu/comment text), help,
    value (get()), raw (get_raw()), visible, editable (visible and not forced by select),
    selected, sym (Symbol or None).
    Hidden symbols/menus (unmet depends, no prompt) are skipped unless show_all=True.
  cfg.set(name, value) raises ConfigError for unknown names, bad type, out-of-range ints,
    then re-evaluates all dependents and selects. Out-of-range values are NEVER clamped
    silently: set() rejects them; load() drops them with a warning naming the new value.
  read_config_file(path) -> {NAME: raw_value}   (no Kconfig needed; for generators)
.config format: CONFIG_X=y | "# CONFIG_X is not set" | CONFIG_X=42 | CONFIG_X="s".
Reading also accepts CONFIG_X=n as "n".
CLI: axconfig.py {defconfig|oldconfig|olddefconfig|savedefconfig} [options]
"""
import argparse
import glob
import os
import re
import sys
from collections import namedtuple

__all__ = ["ConfigError", "parse", "Kconfig", "Config", "Symbol", "Node",
           "read_config_file"]


class ConfigError(Exception):
    pass


def _read_text(path):
    try:
        with open(path, encoding="utf-8-sig") as f:      # tolerate a UTF-8 BOM
            return f.read()
    except OSError as e:
        raise ConfigError("cannot read %s: %s" % (path, e.strerror or e))
    except UnicodeDecodeError:
        raise ConfigError("cannot read %s: not valid UTF-8 text" % path)


_NAME = re.compile(r"[A-Za-z0-9_]+")

# ---------------------------------------------------------------- tokenizer
_TOK = re.compile(r'\s*(?:(&&|\|\||!=|=|!|\(|\))|"((?:[^"\\]|\\.)*)"|\'([^\']*)\'|([^\s&|!=()"\']+))')


def tokenize(line, loc):
    """-> list of (kind, text); kind in op, str, word. '#' outside quotes starts a comment."""
    toks, pos = [], 0
    line = line.rstrip()
    while pos < len(line):
        if line[pos:].strip() == "" or line[pos:].lstrip().startswith("#"):
            break
        m = _TOK.match(line, pos)
        if not m:
            raise ConfigError("%s: cannot tokenize %r" % (loc, line[pos:]))
        pos = m.end()
        if m.group(1):
            toks.append(("op", m.group(1)))
        elif m.group(2) is not None:
            toks.append(("str", re.sub(r'\\(.)', r'\1', m.group(2))))
        elif m.group(3) is not None:
            toks.append(("str", m.group(3)))
        else:
            toks.append(("word", m.group(4)))
    return toks


# --------------------------------------------------------------- expressions
# AST: ('const', str) | ('sym', name) | ('not', e) | ('and', a, b) | ('or', a, b)
#      | ('eq', a, b) | ('ne', a, b)
Y = ("const", "y")


class _ExprParser:
    def __init__(self, toks, loc):
        self.t, self.i, self.loc = toks, 0, loc

    def peek(self):
        return self.t[self.i] if self.i < len(self.t) else (None, None)

    def take(self):
        tok = self.peek()
        self.i += 1
        return tok

    def parse(self):
        e = self.or_()
        if self.i != len(self.t):
            raise ConfigError("%s: unexpected %r in expression" % (self.loc, self.peek()[1]))
        return e

    def or_(self):
        e = self.and_()
        while self.peek() == ("op", "||"):
            self.take()
            e = ("or", e, self.and_())
        return e

    def and_(self):
        e = self.cmp_()
        while self.peek() == ("op", "&&"):
            self.take()
            e = ("and", e, self.cmp_())
        return e

    def cmp_(self):
        e = self.not_()
        k, v = self.peek()
        if k == "op" and v in ("=", "!="):
            self.take()
            e = ("eq" if v == "=" else "ne", e, self.not_())
        return e

    def not_(self):
        if self.peek() == ("op", "!"):
            self.take()
            return ("not", self.not_())
        return self.atom()

    def atom(self):
        k, v = self.take()
        if k is None:
            raise ConfigError("%s: expression ended unexpectedly" % self.loc)
        if k == "op" and v == "(":
            e = self.or_()
            if self.take() != ("op", ")"):
                raise ConfigError("%s: missing ')'" % self.loc)
            return e
        if k == "str":
            return ("const", v)
        if k == "word":
            if v in ("y", "n") or re.fullmatch(r"-?\d+|0[xX][0-9a-fA-F]+", v):
                return ("const", v)
            if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", v):
                return ("sym", v)
        raise ConfigError("%s: bad token %r in expression" % (self.loc, v))


def parse_expr(toks, loc):
    if not toks:
        raise ConfigError("%s: empty expression" % loc)
    return _ExprParser(toks, loc).parse()


def expr_syms(e, out):
    if e[0] == "sym":
        out.add(e[1])
    elif e[0] != "const":
        for sub in e[1:]:
            expr_syms(sub, out)
    return out


def _num(s):
    try:
        return int(s, 0)
    except (ValueError, TypeError):
        return None


# ------------------------------------------------------------- data model
class Symbol:
    def __init__(self, name, loc):
        self.name, self.loc = name, loc
        self.type = None          # bool|int|hex|string
        self.prompts = []         # [(text, cond)]
        self.defaults = []        # [(expr, cond)]
        self.default_locs = []    # parallel to defaults: "file:line"
        self.depends = []         # [expr] (own + enclosing menu/if)
        self.selects = []         # [(target name, cond)]
        self.ranges = []          # [(lo expr, hi expr, cond)]
        self.help = ""

    @property
    def prompt(self):
        return self.prompts[0][0] if self.prompts else None


class Node:
    """Menu tree node. kind: root|menu|symbol|comment. Use kc.root for UI trees."""
    def __init__(self, kind, title=None, sym=None, parent=None, dep=None):
        self.kind, self.title, self.sym, self.parent = kind, title, sym, parent
        self.dep = dep or []      # expressions of enclosing menu/if/depends (shown-only-if)
        self.children = []


class Kconfig:
    def __init__(self):
        self.syms = {}            # ordered by first definition
        self.root = Node("root")
        self.mainmenu = "Configuration"
        self.files = []

    def validate(self):
        self.warnings = []
        for s in self.syms.values():
            if s.type is None:
                raise ConfigError("%s: symbol %s has no type" % (s.loc, s.name))
            for (e, _c), dloc in zip(s.defaults, s.default_locs):
                self._check_default(s, e, dloc)
            refs = set()
            for e in s.depends:
                expr_syms(e, refs)
            for e, c in s.defaults:
                expr_syms(e, refs)
                expr_syms(c, refs)
            for t, c in s.selects:
                refs.add(t)
                expr_syms(c, refs)
                if t in self.syms and self.syms[t].type != "bool":
                    raise ConfigError("%s: %s selects non-bool %s" % (s.loc, s.name, t))
            for lo, hi, c in s.ranges:
                for e in (lo, hi, c):
                    expr_syms(e, refs)
            for _, c in s.prompts:
                expr_syms(c, refs)
            for r in sorted(refs):
                if r not in self.syms:
                    raise ConfigError("%s: %s references undefined symbol %s" % (s.loc, s.name, r))
        self._find_cycles()

    def _check_default(self, s, e, loc):
        if e[0] == "const":
            v = e[1]
            ok = {"bool": v in ("y", "n"),
                  "int": re.fullmatch(r"-?\d+", v) is not None,
                  "hex": re.fullmatch(r"0[xX][0-9a-fA-F]+", v) is not None,
                  "string": True}[s.type]
            if not ok:
                raise ConfigError("%s: default %r is not a valid %s value for %s" % (loc, v, s.type, s.name))
        elif e[0] == "sym" and e[1] not in self.syms:
            raise ConfigError("%s: default %s for %s %s is neither a defined symbol nor a valid "
                              "literal (strings must be quoted)" % (loc, e[1], s.type, s.name))

    def _find_cycles(self):
        """Static check over depends/select edges (Tarjan SCC). Warnings only."""
        edges = {n: set() for n in self.syms}
        for s in self.syms.values():
            refs = set()
            for d in s.depends:
                expr_syms(d, refs)
            refs.update(t for t, _ in s.selects)
            edges[s.name] = {r for r in refs if r in self.syms}
        index, low, onstk, stack, counter = {}, {}, set(), [], [0]

        def strong(v):
            index[v] = low[v] = counter[0]
            counter[0] += 1
            stack.append(v)
            onstk.add(v)
            for w in sorted(edges[v]):
                if w not in index:
                    strong(w)
                    low[v] = min(low[v], low[w])
                elif w in onstk:
                    low[v] = min(low[v], index[w])
            if low[v] == index[v]:
                comp = []
                while True:
                    w = stack.pop()
                    onstk.discard(w)
                    comp.append(w)
                    if w == v:
                        break
                if len(comp) > 1 or v in edges[v]:
                    names = sorted(comp)
                    self.warnings.append("%s: dependency cycle among %s" % (
                        self.syms[names[0]].loc, ", ".join(names)))

        import sys as _sys
        _sys.setrecursionlimit(max(_sys.getrecursionlimit(), 4 * len(self.syms) + 100))
        for v in self.syms:
            if v not in index:
                strong(v)


# ------------------------------------------------------------------ parser
_TYPES = {"bool": "bool", "int": "int", "hex": "hex", "string": "string"}
_DEFS = {"def_bool": "bool", "def_int": "int", "def_hex": "hex", "def_string": "string"}
_UNSUPPORTED = {"tristate", "def_tristate", "choice", "endchoice", "imply", "option",
                "optional", "modules", "visible", "allnoconfig_y", "env"}


def parse(path, srctree=None):
    kc = Kconfig()
    srctree = srctree or os.path.dirname(os.path.abspath(path))
    _Parser(kc, srctree).file(path, kc.root, [], [])
    kc.validate()
    return kc


class _Parser:
    def __init__(self, kc, srctree):
        self.kc, self.srctree, self.stack = kc, srctree, []

    def file(self, path, parent, deps, ifdeps):
        real = os.path.realpath(path)
        if real in self.stack:
            raise ConfigError("%s: recursive source" % path)
        lines = _read_text(path).replace("\r\n", "\n").split("\n")
        self.stack.append(real)
        self.kc.files.append(path)
        self.block(path, lines, parent, deps, ifdeps)
        self.stack.pop()

    def block(self, path, lines, parent, deps, ifdeps):
        i, n = 0, len(lines)
        menu_stack = []   # (node, saved_deps, kind) for menu / if
        cur = parent
        cur_deps = list(deps)
        cursym = None
        curnode = None
        while i < n:
            lineno = i + 1
            loc = "%s:%d" % (path, lineno)
            raw = lines[i]
            i += 1
            toks = tokenize(raw, loc)
            if not toks:
                continue
            kw = toks[0][1] if toks[0][0] == "word" else None
            rest = toks[1:]
            if kw in ("config", "menuconfig"):
                if len(rest) != 1 or rest[0][0] != "word":
                    raise ConfigError("%s: '%s' needs one name" % (loc, kw))
                name = rest[0][1]
                if not _NAME.fullmatch(name):
                    raise ConfigError("%s: invalid symbol name %r (allowed: A-Z a-z 0-9 _)" % (loc, name))
                sym = self.kc.syms.get(name)
                if sym is None:
                    sym = self.kc.syms[name] = Symbol(name, loc)
                cursym = sym
                sym.depends.extend(cur_deps)
                curnode = Node("symbol", sym=sym, parent=cur, dep=list(cur_deps))
                cur.children.append(curnode)
            elif kw == "help" or kw == "---help---":
                if cursym is None:
                    raise ConfigError("%s: help outside a config" % loc)
                body, indent = [], None
                while i < n:
                    ln = lines[i]
                    if ln.strip() == "":
                        body.append("")
                        i += 1
                        continue
                    ind = len(ln) - len(ln.lstrip())
                    if indent is None:
                        indent = ind
                    if ind < indent or indent == 0:
                        break
                    body.append(ln[indent:].rstrip())
                    i += 1
                cursym.help = "\n".join(body).strip("\n")
            elif kw in _TYPES or kw in _DEFS:
                self.need_sym(cursym, kw, loc)
                t = _TYPES.get(kw) or _DEFS[kw]
                if cursym.type not in (None, t):
                    raise ConfigError("%s: %s redefined as %s (was %s)" % (loc, cursym.name, t, cursym.type))
                cursym.type = t
                if kw in _TYPES:
                    if rest:
                        text, cond = self.prompt_if(rest, loc)
                        cursym.prompts.append((text, cond))
                else:
                    val, cond = self.val_if(rest, loc)
                    cursym.defaults.append((val, cond))
                    cursym.default_locs.append(loc)
            elif kw == "prompt":
                self.need_sym(cursym, kw, loc)
                cursym.prompts.append(self.prompt_if(rest, loc))
            elif kw == "default":
                self.need_sym(cursym, kw, loc)
                cursym.defaults.append(self.val_if(rest, loc))
                cursym.default_locs.append(loc)
            elif kw == "depends":
                if not rest or rest[0] != ("word", "on"):
                    raise ConfigError("%s: expected 'depends on'" % loc)
                e = parse_expr(rest[1:], loc)
                if cursym is not None:
                    cursym.depends.append(e)
                elif cur.kind == "menu" and not cur.children:
                    cur.dep.append(e)          # 'depends on' right after 'menu'
                    cur_deps = cur_deps + [e]
                else:
                    raise ConfigError("%s: 'depends on' outside a config or menu header" % loc)
            elif kw == "select":
                self.need_sym(cursym, kw, loc)
                if not rest or rest[0][0] != "word":
                    raise ConfigError("%s: select needs a symbol" % loc)
                cond = self.split_if(rest[1:], loc)
                cursym.selects.append((rest[0][1], cond))
            elif kw == "range":
                self.need_sym(cursym, kw, loc)
                if len(rest) < 2:
                    raise ConfigError("%s: range needs two values" % loc)
                lo = parse_expr(rest[0:1], loc)
                hi = parse_expr(rest[1:2], loc)
                cursym.ranges.append((lo, hi, self.split_if(rest[2:], loc)))
            elif kw == "comment":
                cursym = None
                text = self.one_str(rest, loc)
                cur.children.append(Node("comment", title=text, parent=cur, dep=list(cur_deps)))
            elif kw == "mainmenu":
                self.kc.mainmenu = self.one_str(rest, loc)
            elif kw == "menu":
                cursym = None
                node = Node("menu", title=self.one_str(rest, loc), parent=cur, dep=list(cur_deps))
                cur.children.append(node)
                menu_stack.append((cur, cur_deps, "menu", loc))
                cur = node
            elif kw == "endmenu":
                cursym = None
                if not menu_stack or menu_stack[-1][2] != "menu":
                    raise ConfigError("%s: endmenu without menu" % loc)
                cur, cur_deps, _, _ = menu_stack.pop()
            elif kw == "if":
                cursym = None
                menu_stack.append((cur, cur_deps, "if", loc))
                cur_deps = cur_deps + [parse_expr(rest, loc)]
            elif kw == "endif":
                cursym = None
                if not menu_stack or menu_stack[-1][2] != "if":
                    raise ConfigError("%s: endif without if" % loc)
                cur, cur_deps, _, _ = menu_stack.pop()
            elif kw == "source":
                cursym = None
                rel = self.one_str(rest, loc)
                if ".." in rel.replace("\\", "/").split("/") or os.path.isabs(rel):
                    raise ConfigError("%s: source path %r must be relative and stay inside the tree" % (loc, rel))
                full = os.path.join(self.srctree, rel)
                if any(ch in rel for ch in "*?["):
                    # glob: sorted for determinism; zero matches is fine
                    for m in sorted(glob.glob(full)):
                        if os.path.isfile(m):
                            self.file(m, cur, cur_deps, [])
                else:
                    self.file(full, cur, cur_deps, [])
            elif kw in _UNSUPPORTED:
                raise ConfigError("%s: Kconfig keyword '%s' is not supported by axconfig" % (loc, kw))
            else:
                raise ConfigError("%s: unknown keyword %r" % (loc, raw.strip()))
        if menu_stack:
            raise ConfigError("%s: unterminated %s opened at %s" % (path, menu_stack[-1][2], menu_stack[-1][3]))

    # helpers
    @staticmethod
    def need_sym(sym, kw, loc):
        if sym is None:
            raise ConfigError("%s: '%s' outside a config entry" % (loc, kw))

    @staticmethod
    def one_str(rest, loc):
        if len(rest) != 1 or rest[0][0] not in ("str", "word"):
            raise ConfigError("%s: expected one string" % loc)
        return rest[0][1]

    @staticmethod
    def split_if(toks, loc):
        if not toks:
            return Y
        if toks[0] != ("word", "if"):
            raise ConfigError("%s: expected 'if'" % loc)
        return parse_expr(toks[1:], loc)

    def prompt_if(self, rest, loc):
        if not rest or rest[0][0] != "str":
            raise ConfigError("%s: prompt must be a quoted string" % loc)
        return rest[0][1], self.split_if(rest[1:], loc)

    def val_if(self, rest, loc):
        idx = next((k for k, t in enumerate(rest) if t == ("word", "if")), len(rest))
        return parse_expr(rest[:idx], loc), self.split_if(rest[idx:], loc)


# --------------------------------------------------------------- evaluator
def _unquote(s):
    return s.replace("\\", "\\\\").replace('"', '\\"')


Entry = namedtuple("Entry", "kind depth name type prompt title help value raw visible "
                            "editable selected sym")


class Config:
    """User settings + resolved values for a Kconfig. All reads see resolved state."""
    MAX_PASSES = 64

    def __init__(self, kc):
        self.kc = kc
        self.user = {}            # name -> raw string, only explicit user choices
        self.vals = {}            # name -> resolved raw string
        self._vis, self._sel = {}, {}
        self.dirty = True
        self.new_syms = []        # symbols not present in the last loaded .config
        self.warnings = []        # problems found by load()
        self.modified = False
        self._deps = {}
        self._overrides = {}
        self.recompute()

    # ---- user input
    def _check(self, sym, raw):
        if sym.type == "bool":
            if raw not in ("y", "n"):
                raise ConfigError("%s: bool must be y or n, got %r" % (sym.name, raw))
        elif sym.type == "int":
            if not re.fullmatch(r"-?\d+", raw):
                raise ConfigError("%s: not a decimal integer: %r" % (sym.name, raw))
            if not -2**63 <= int(raw) < 2**63:
                raise ConfigError("%s: integer %s does not fit in 64 bits" % (sym.name, raw))
        elif sym.type == "hex":
            if not re.fullmatch(r"0[xX][0-9a-fA-F]+", raw):
                raise ConfigError("%s: hex must look like 0x1F, got %r" % (sym.name, raw))
            if int(raw, 16) >= 2**64:
                raise ConfigError("%s: hex value %s does not fit in 64 bits" % (sym.name, raw))
        self._check_range(sym, raw)

    def _check_range(self, sym, raw):
        if sym.type not in ("int", "hex"):
            return
        for lo, hi, cond in sym.ranges:
            if self._ev(cond) == "y":
                lo_v, hi_v, v = _num(self._ev(lo)), _num(self._ev(hi)), _num(raw)
                if None not in (lo_v, hi_v, v) and not lo_v <= v <= hi_v:
                    raise ConfigError("%s: %s is outside the allowed range %d..%d" % (sym.name, raw, lo_v, hi_v))
                return

    def set(self, name, value):
        if name not in self.kc.syms:
            raise ConfigError("unknown symbol %s" % name)
        sym = self.kc.syms[name]
        raw = {True: "y", False: "n"}.get(value, value) if isinstance(value, bool) else str(value)
        self._check(sym, raw)
        self.user[name] = raw
        self.recompute()
        self.modified = True

    def unset(self, name):
        self.user.pop(name, None)
        self.recompute()
        self.modified = True

    def load(self, path):
        """Load a .config (or defconfig fragment): sets user values for known visible symbols;
        unknown symbols are ignored. Records symbols missing from the file in self.new_syms."""
        self.warnings = []
        dups = []
        found = read_config_file(path, warnings=dups)
        self.load_dict(found, present=found, origin=path)
        self.warnings = dups + self.warnings
        return found

    def load_dict(self, values, present=None, origin=".config"):
        """Like load() but from a dict; `present` = names that count as already
        in the user's .config (the rest of kc.syms are reported in new_syms).
        Invalid values never pass silently: they are dropped and a warning in
        self.warnings names the key, the problem and the value used instead."""
        present = values if present is None else present
        self.user, self.warnings = {}, []
        bad = []
        self.recompute()                      # ranges may depend on other symbols
        for name, raw in values.items():
            sym = self.kc.syms.get(name)
            if sym is None:
                continue
            try:
                self._check(sym, raw)
            except ConfigError as e:
                bad.append((name, raw, str(e)))
                continue
            self.user[name] = raw
        self.new_syms = [n for n in self.kc.syms if n not in present]
        self.recompute()
        # range checks need the final values of other symbols: re-check with all loaded
        for name in list(self.user):
            sym = self.kc.syms[name]
            if sym.type in ("int", "hex") and self._vis.get(name):
                try:
                    self._check_range(sym, self.user[name])
                except ConfigError as e:
                    bad.append((name, self.user.pop(name), str(e)))
        if bad:
            self.recompute()
        for name, raw, why in bad:
            self.warnings.append("%s: CONFIG_%s=%s rejected (%s); using %s" % (
                origin, name, raw, why.split(": ", 1)[-1], self._shown(name)))
        self.modified = False

    def _shown(self, name):
        s, v = self.kc.syms[name], self.vals[name]
        return v if s.type != "string" else '"%s"' % v

    load_defconfig = load

    # ---- queries
    def get_raw(self, name):
        return self.vals[name]

    def get(self, name):
        sym = self.kc.syms[name]
        raw = self.vals[name]
        if sym.type in ("bool", "string"):
            return raw
        return _num(raw) if _num(raw) is not None else 0

    def visible(self, name):
        return self._vis[name]

    def selected(self, name):
        return self._sel[name]

    def items(self):
        return [(n, self.get(n)) for n in self.kc.syms]

    # ---- resolution
    def _ev(self, e):
        k = e[0]
        if k == "const":
            return e[1]
        if k == "sym":
            return self.vals.get(e[1], "n")
        if k == "not":
            return "n" if self._ev(e[1]) == "y" else "y"
        if k == "and":
            return "y" if self._ev(e[1]) == "y" and self._ev(e[2]) == "y" else "n"
        if k == "or":
            return "y" if self._ev(e[1]) == "y" or self._ev(e[2]) == "y" else "n"
        a, b = self._ev(e[1]), self._ev(e[2])
        na, nb = _num(a), _num(b)
        same = (na == nb) if (na is not None and nb is not None) else (a == b)
        return "y" if same == (k == "eq") else "n"

    def eval_expr(self, e):
        """Evaluate a parsed expression against current values -> raw string."""
        return self._ev(e)

    def _default(self, sym):
        for expr, cond in sym.defaults:
            if self._ev(cond) == "y":
                return self._ev(expr)
        return {"bool": "n", "int": "0", "hex": "0x0", "string": ""}[sym.type]

    def _clamp(self, sym, raw):
        if sym.type not in ("int", "hex"):
            return raw
        for lo, hi, cond in sym.ranges:
            if self._ev(cond) == "y":
                lo_v, hi_v, v = _num(self._ev(lo)), _num(self._ev(hi)), _num(raw)
                if None in (lo_v, hi_v, v):
                    return raw
                v = min(max(v, lo_v), hi_v)
                return hex(v) if sym.type == "hex" else str(v)
        return raw

    def recompute(self):
        kc = self.kc
        init = {n: ("n" if s.type == "bool" else {"int": "0", "hex": "0x0", "string": ""}[s.type])
                for n, s in kc.syms.items()}
        self.vals = dict(init)
        for _ in range(self.MAX_PASSES):
            sel = {n: False for n in kc.syms}
            for s in kc.syms.values():
                if self.vals[s.name] == "y" and s.type == "bool":
                    for t, c in s.selects:
                        if self._ev(c) == "y":
                            sel[t] = True
            new, vis, depsok = {}, {}, {}
            for s in kc.syms.values():
                deps_ok = all(self._ev(d) == "y" for d in s.depends)
                depsok[s.name] = deps_ok
                shown = deps_ok and any(self._ev(c) == "y" for _, c in s.prompts)
                vis[s.name] = shown
                if s.type == "bool":
                    if sel[s.name]:
                        v = "y"
                    elif not deps_ok:
                        v = "n"
                    elif shown and s.name in self.user:
                        v = self.user[s.name]
                    else:
                        v = self._default(s)
                else:
                    if not deps_ok:
                        v = init[s.name]
                    elif shown and s.name in self.user:
                        v = self.user[s.name]
                    else:
                        v = self._default(s)
                    v = self._clamp(s, v)
                new[s.name] = v
            if new == self.vals:
                self._vis, self._sel, self._deps = vis, sel, depsok
                self._overrides = {}
                for s in kc.syms.values():
                    if self.vals[s.name] == "y" and s.type == "bool":
                        for t, c in s.selects:
                            if self._ev(c) == "y" and not depsok[t]:
                                self._overrides.setdefault(t, []).append(s.name)
                return
            self.vals = new
        raise ConfigError("configuration does not converge (dependency cycle?)")

    def select_warnings(self):
        return ["CONFIG_%s is forced on by select from %s although its 'depends on' is unmet"
                % (t, ", ".join("CONFIG_" + x for x in by)) for t, by in sorted(self._overrides.items())]

    def entries(self, show_all=False):
        """Flat list of Entry in menu order for UIs (see module docstring)."""
        out = []

        def walk(node, depth):
            for ch in node.children:
                if ch.kind == "symbol":
                    sym = ch.sym
                    vis = self._vis[sym.name]
                    if vis or show_all:
                        out.append(Entry("symbol", depth, sym.name, sym.type, sym.prompt, None,
                                         sym.help, self.get(sym.name), self.vals[sym.name], vis,
                                         vis and not self._sel[sym.name], self._sel[sym.name], sym))
                else:
                    vis = all(self._ev(d) == "y" for d in ch.dep)
                    if not (vis or show_all):
                        continue
                    out.append(Entry(ch.kind, depth, None, None, None, ch.title, None, None, None,
                                     vis, False, False, None))
                    if ch.kind == "menu":
                        walk(ch, depth + 1)
        walk(self.kc.root, 0)
        return out

    # ---- output
    def _line(self, name):
        s, v = self.kc.syms[name], self.vals[name]
        if s.type == "bool":
            return "CONFIG_%s=y" % name if v == "y" else "# CONFIG_%s is not set" % name
        if s.type == "string":
            return 'CONFIG_%s="%s"' % (name, _unquote(v))
        return "CONFIG_%s=%s" % (name, v)

    def _active(self, name):
        """Symbols that are meaningless (unmet dependencies) are omitted from .config
        except bools, which are written as 'is not set'."""
        s = self.kc.syms[name]
        return s.type == "bool" or all(self._ev(d) == "y" for d in s.depends)

    def render(self):
        out = ["#", "# Automatically generated by scripts/axconfig.py. Do not edit.", "#"]
        out += [self._line(n) for n in self.kc.syms if self._active(n)]
        return "\n".join(out) + "\n"

    def write(self, path):
        _atomic_write(path, self.render())
        self.modified = False

    def write_defconfig(self, path):
        """Minimal config: only values that differ from the default (what a fresh
        resolve without user input would give)."""
        base = Config(self.kc)
        out = ["# Minimal config written by axconfig savedefconfig"]
        for n in self.kc.syms:
            if self.vals[n] != base.vals[n] and self._active(n):
                out.append(self._line(n))
        _atomic_write(path, "\n".join(out) + "\n")


def _atomic_write(path, text):
    tmp = "%s.tmp.%d" % (path, os.getpid())
    try:
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(text)
        os.replace(tmp, path)
    except OSError as e:
        raise ConfigError("cannot write %s: %s" % (path, e.strerror or e))
    finally:
        try:
            os.unlink(tmp)
        except OSError:
            pass


_CFG = re.compile(r'^CONFIG_([A-Za-z0-9_]+)=(.*)$')
_NOTSET = re.compile(r'^#\s*CONFIG_([A-Za-z0-9_]+) is not set\s*$')


def read_config_file(path, warnings=None):
    """Parse a .config/defconfig -> {NAME: raw}. Strings are unquoted/unescaped. Bool-n is 'n'.
    Duplicate keys: last wins and a message is appended to `warnings` (list) if given."""
    res, seen = {}, {}
    for no, line in enumerate(_read_text(path).replace("\r\n", "\n").split("\n"), 1):
        if not line.strip():
            continue
        m = _NOTSET.match(line)
        if m:
            name, val = m.group(1), "n"
        elif line.lstrip().startswith("#"):
            continue
        else:
            m = _CFG.match(line)
            if not m:
                raise ConfigError("%s:%d: malformed line %r" % (path, no, line))
            name, val = m.group(1), m.group(2)
            if val.startswith('"'):
                if len(val) < 2 or not val.endswith('"'):
                    raise ConfigError("%s:%d: unterminated string" % (path, no))
                val = re.sub(r'\\(.)', r'\1', val[1:-1])
        if name in seen and warnings is not None:
            warnings.append("%s:%d: duplicate CONFIG_%s (first at line %d), last value wins"
                            % (path, no, name, seen[name]))
        seen.setdefault(name, no)
        res[name] = val
    return res


# --------------------------------------------------------------------- CLI
def _main(argv=None):
    ap = argparse.ArgumentParser(prog="axconfig.py", description=__doc__.split("\n")[0])
    ap.add_argument("command", choices=["defconfig", "oldconfig", "olddefconfig", "savedefconfig"])
    ap.add_argument("file", nargs="?", help="defconfig input (defconfig) or output (savedefconfig)")
    ap.add_argument("--kconfig", default="Kconfig")
    ap.add_argument("--config", default=os.environ.get("CONFIG", ".config"))
    ap.add_argument("--defconfig", default=None,
                    help="oldconfig: fill symbols missing from .config from this defconfig "
                         "(default: configs/x86_64_defconfig if it exists, else Kconfig defaults)")
    ap.add_argument("-q", "--quiet", action="store_true")
    a = ap.parse_args(argv)
    say = (lambda *x: None) if a.quiet else (lambda m: print(m))

    def warn(msg):                      # warnings are never hidden by -q
        print("axconfig: warning: %s" % msg, file=sys.stderr)

    def unknowns(found, origin):
        for n in found:
            if n not in kc.syms:
                warn("%s: CONFIG_%s is not defined by any Kconfig, dropped" % (origin, n))

    try:
        kc = parse(a.kconfig)
        for w in kc.warnings:
            warn(w)
        cfg = Config(kc)
        if a.command == "defconfig":
            if not a.file:
                ap.error("defconfig needs a defconfig file")
            found = cfg.load(a.file)
            unknowns(found, a.file)
            for w in cfg.warnings:
                warn(w)
            for w in cfg.select_warnings():
                warn(w)
            cfg.write(a.config)
            say("axconfig: wrote %s from %s" % (a.config, a.file))
        elif a.command in ("oldconfig", "olddefconfig"):
            dpath = a.defconfig or os.path.join(os.path.dirname(os.path.abspath(a.kconfig)),
                                                "configs", "x86_64_defconfig")
            if a.defconfig and not os.path.exists(dpath):
                raise ConfigError("defconfig %s not found" % dpath)
            fill = read_config_file(dpath) if os.path.exists(dpath) else {}
            if os.path.exists(a.config):
                dups = []
                found = read_config_file(a.config, warnings=dups)
                unknowns(found, a.config)
                merged = dict(fill)
                merged.update(found)           # existing values always win
                cfg.load_dict(merged, present=found, origin=a.config)
                for w in dups + cfg.warnings:
                    warn(w)
                for n in cfg.new_syms:
                    say("axconfig: new symbol CONFIG_%s = %s%s" % (
                        n, cfg.get_raw(n), " (from defconfig)" if n in fill else " (default)"))
            else:
                say("axconfig: %s missing, using %s" % (a.config, dpath if fill else "Kconfig defaults"))
                cfg.load_dict(fill, present={}, origin=dpath)
                for w in cfg.warnings:
                    warn(w)
            for w in cfg.select_warnings():
                warn(w)
            cfg.write(a.config)
            say("axconfig: wrote %s" % a.config)
        else:
            if os.path.exists(a.config):
                cfg.load(a.config)
                for w in cfg.warnings:
                    warn(w)
            out = a.file or "defconfig"
            cfg.write_defconfig(out)
            say("axconfig: wrote %s" % out)
    except (ConfigError, OSError, UnicodeError, RecursionError) as e:
        print("axconfig: error: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(_main())
