#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""release-manifest.py - render manifest.json and RELEASE-NOTES.md for scripts/release.sh (T036).

Not meant to be run by hand; release.sh passes everything through the environment (RM_*).
Deterministic: no wall clock, no host data, stable key order. Strings are scrubbed of the
home directory, /home/<user> paths and the hostname before they are written.
"""
import hashlib
import json
import os
import re
import subprocess
import sys

OUTCOMES = ("pass", "fail", "timeout", "crash", "harness_error")


def die(msg, rc=1):
    print("release: %s" % msg, file=sys.stderr)
    sys.exit(rc)


def env(name, default=None):
    v = os.environ.get(name, default)
    if v is None:
        die("internal error: %s not set" % name, 2)
    return v


HOME = os.environ.get("HOME", "")
HOST = env("RM_HOSTNAME", "")


def scrub(s):
    if not isinstance(s, str):
        return s
    if HOME and HOME != "/":
        s = s.replace(HOME, "<home>")
    s = re.sub(r"/home/[^/\s\"']+", "<home>", s)
    if HOST:
        s = re.sub(r"(?<![A-Za-z0-9_-])%s(?![A-Za-z0-9_-])" % re.escape(HOST), "<host>", s)
    return s


def sha256_size(path):
    h = hashlib.sha256()
    n = 0
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
            n += len(chunk)
    return h.hexdigest(), n


def git(*args):
    try:
        r = subprocess.run(["git", "-C", env("RM_ROOT")] + list(args), capture_output=True,
                           text=True, check=False)
    except OSError:
        return None
    return r.stdout if r.returncode == 0 else None


def read_options(path):
    """CONFIG_X=value lines (config.mk or .config) -> {X: raw value}; '# CONFIG_X is not set' -> 'n'."""
    opts = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            m = re.match(r"CONFIG_([A-Za-z0-9_]+)=(.*)$", line)
            if m:
                opts[m.group(1)] = scrub(m.group(2))
                continue
            m = re.match(r"# CONFIG_([A-Za-z0-9_]+) is not set$", line)
            if m:
                opts.setdefault(m.group(1), "n")
    return dict(sorted(opts.items()))


def load_tests(path):
    try:
        with open(path, encoding="utf-8") as f:
            rep = json.load(f)
    except (OSError, ValueError) as e:
        die("test result file %s is not readable JSON: %s" % ("(AXV_TEST_JSON)", e), 2)
    if not isinstance(rep, dict) or rep.get("schema") != 1 or not isinstance(rep.get("cases"), list):
        die("test result file is not an axv-test --json report (schema 1)", 2)
    cases = []
    for c in rep["cases"]:
        if not isinstance(c, dict) or "name" not in c or "outcome" not in c:
            die("test result file has a malformed case entry", 2)
        cases.append({
            "name": scrub(str(c["name"])),
            "outcome": c["outcome"],
            "reason": scrub(c.get("reason")),
            "exit_code": c.get("exit_code"),
            "duration_s": c.get("duration_s"),
            "note": scrub(c.get("note")),
        })
    cases.sort(key=lambda c: c["name"])
    counts = {"total": len(cases)}
    for o in OUTCOMES:
        counts[o] = sum(1 for c in cases if c["outcome"] == o)
    return rep, cases, counts


def known_limitations(path):
    out = []
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                m = re.match(r"\s*[-*]\s+(.*\S)\s*$", line)
                if m:
                    out.append(scrub(m.group(1)))
    except OSError:
        die("cannot read %s" % "docs/KNOWN-LIMITATIONS.md", 2)
    if not out:
        die("docs/KNOWN-LIMITATIONS.md has no bullet entries; a release must list its known limitations")
    return out


def previous_release(out_dir, commit):
    """Newest earlier release commit: from sibling manifests in AXV_OUT, else a v*/release-* tag."""
    best = None
    try:
        names = sorted(os.listdir(out_dir))
    except OSError:
        names = []
    for n in names:
        p = os.path.join(out_dir, n, "manifest.json")
        try:
            with open(p, encoding="utf-8") as f:
                m = json.load(f)
            c, ver = m["git"]["commit"], m["version"]
        except (OSError, ValueError, KeyError, TypeError):
            continue
        if c == commit or not re.fullmatch(r"[0-9a-f]{40}", c):
            continue
        if git("merge-base", "--is-ancestor", c, commit) is None:
            # merge-base --is-ancestor prints nothing; None means non-zero exit
            continue
        cnt = git("rev-list", "--count", "%s..%s" % (c, commit))
        if cnt is None:
            continue
        key = (int(cnt), ver)
        if best is None or key < best[0]:
            best = (key, c, ver)
    if best:
        return best[1], best[2]
    for pat in ("v[0-9]*", "release-*"):
        t = git("describe", "--tags", "--abbrev=0", "--match", pat, commit + "^")
        if t and t.strip():
            tag = t.strip()
            c = git("rev-parse", tag + "^{commit}")
            if c:
                return c.strip(), tag
    return None, None


def main():
    version = env("RM_VERSION")
    commit = env("RM_COMMIT")
    dirty = env("RM_DIRTY") == "1"
    unpushed = env("RM_UNPUSHED") == "1"
    epoch = int(env("RM_EPOCH"))
    iso_name = env("RM_ISO_NAME")
    stage = env("RM_STAGE")

    iso_sha, iso_size = sha256_size(env("RM_ISO"))
    kern_sha, kern_size = sha256_size(env("RM_KERNEL"))
    rep, cases, counts = load_tests(env("RM_TEST_JSON"))
    limits = known_limitations(env("RM_LIMITS"))
    tools = {}
    for line in env("RM_TOOLS", "").splitlines():
        k, _, v = line.partition("=")
        if k:
            tools[k] = scrub(v) if v else None

    manifest = {
        "schema": 1,
        "version": version,
        "git": {"commit": commit, "dirty": dirty},
        "reproducible_from_origin": not unpushed,
        "source_date_epoch": epoch,
        "artifacts": {
            "iso": {"file": iso_name, "sha256": iso_sha, "size": iso_size},
            "kernel": {"file": "kernel.elf", "sha256": kern_sha, "size": kern_size,
                       "note": "not copied into the release directory"},
        },
        "config": {"sha256": env("RM_CONFIG_HASH"), "source": env("RM_CONFIG_SRC"),
                   "options": read_options(env("RM_CONFIG_FILE"))},
        "tools": dict(sorted(tools.items())),
        "tests": {"status": "pass", "harness_schema": rep.get("schema"), "counts": counts,
                  "cases": cases},
        "known_limitations": limits,
        "release_notes": "RELEASE-NOTES.md",
    }
    with open(os.path.join(stage, "manifest.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps(manifest, indent=2, sort_keys=True, ensure_ascii=True) + "\n")

    prev_c, prev_name = previous_release(env("RM_OUT"), commit)
    rng = "%s..%s" % (prev_c, commit) if prev_c else commit
    log = git("log", "--no-merges", "--format=%h %s", rng) or ""
    lines = [scrub(l) for l in log.splitlines() if l.strip()]
    cap = int(env("RM_NOTES_MAX", "50"))
    notes = ["# Axiovarn %s" % version, "",
             "- Commit: `%s`" % commit,
             "- Working tree: %s" % ("DIRTY (built with ALLOW_DIRTY=1)" if dirty else "clean"),
             "- Reproducible from origin/main: %s" % ("no (ALLOW_UNPUSHED=1)" if unpushed else "yes"),
             "- ISO: `%s` (%d bytes, sha256 `%s`)" % (iso_name, iso_size, iso_sha),
             "- Kernel: `kernel.elf` (%d bytes, sha256 `%s`) is inside the ISO and is not shipped separately" % (kern_size, kern_sha),
             "- SOURCE_DATE_EPOCH: %d" % epoch,
             "- Build config sha256: `%s`" % env("RM_CONFIG_HASH"), "",
             "## Changes since %s" % (("`%s`" % prev_name) if prev_c else "the start of history (no previous release found)"), ""]
    notes += ["- " + l for l in lines[:cap]] or ([] if lines else ["- (no commits)"])
    if len(lines) > cap:
        notes.append("- (%d earlier commits not listed)" % (len(lines) - cap))
    notes += ["", "## Known limitations", ""] + ["- " + l for l in limits]
    notes += ["", "## Test results", "",
              "%d of %d cases passed." % (counts["pass"], counts["total"]), "",
              "| Case | Outcome | Reason |", "|---|---|---|"]
    for c in cases:
        notes.append("| %s | %s | %s |" % (c["name"], c["outcome"], (c["reason"] or "").replace("|", "\\|")))
    notes += ["", "Full details: `manifest.json`. Checksums: `SHA256SUMS`.", ""]
    with open(os.path.join(stage, "RELEASE-NOTES.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(notes))


if __name__ == "__main__":
    main()
