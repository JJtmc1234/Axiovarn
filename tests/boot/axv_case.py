#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Axiovarn boot test case loader (T004, owner L08-W04).

A case file (tests/boot/cases/*.case) is plain text, one `key=value` per line.
Blank lines and lines starting with '#' are ignored. Keys:

  name          required. [A-Za-z0-9_.-]+, must equal the file stem.
  image         required. Path to ISO/kernel/disk image. Relative paths resolve
                against the directory of the case file. ${VAR} and ${VAR:-default}
                are expanded from the environment (unset without default: left
                verbatim and listed in Case.unresolved; the runner must refuse to run it).
                Never under /dev/.
  timeout       seconds, integer 1..3600. Default 60.
  expect_suites comma separated suite names (no spaces inside a name) that must
                each appear with BEGIN..END and pass. Default: empty (the case
                then only requires a clean run; the entry point decides).
  accel         kvm | tcg | auto. Default auto.
  expect_banner text (rest of line, spaces allowed) that the serial log must
                contain. A case passes only if all its expectations hold.
  firmware      uefi | bios. Default uefi (matches run.sh). Passed as AXV_FIRMWARE.
                An image ending in .img (BIOS boot sector) requires firmware=bios.
  devices       comma list of device presets from a CLOSED vocabulary:
                virtio-blk. Default none. Unknown, duplicate or empty entries are
                errors. Passed to run.sh as `--device NAME` per entry.
  expect_exit   only value: debug. Judge only after QEMU exits via isa-debug-exit (status 33).
  expect_result only value: fail. Negative control: the case passes only if the guest
                really fails. Requires fail_marker (and fail_marker requires it).
  fail_marker   text (rest of line, spaces allowed, non-empty) that must be on serial
                for an expect_result=fail case.
  serial_input  path (relative to the case file) of a file whose bytes are sent to the guest's COM1.
                Needs input_after. Exactly one of serial_input / serial_input_text.
  serial_input_text  inline input; escapes \\n \\r \\t \\\\ are decoded. A final newline is added if missing.
  input_after   text (rest of line) that must appear on serial before any input is sent. Required with
                serial_input*. If it never appears the case FAILS ("input never sent"), it never passes.
  input_delay_ms  pause between input lines, 0..10000, default 200.
  serial_input_key_ms  0..1000, default 0 = each line is one write; N>0 types one byte per write, N ms apart.
  input_control text that MUST appear on serial after the input is sent, while expect_banner must NOT
                (negative control for the input path: proves a missing echo fails). Needs serial_input*,
                expect_banner and expect_exit=debug; passes only on a real guest exit 33.
  memory        guest RAM: integer MiB, optionally suffixed M or G. Default 256M.
  smp           CPU count, integer 1..64. Default 1.

A case needs expect_banner, expect_suites, or expect_result=fail + fail_marker.
Unknown keys, duplicate keys, missing required keys and bad values are errors.

API:  load_case(path) -> Case;  load_cases(dir_or_files) -> [Case] sorted by name;
      load_dir(dir); CaseError.  Case: name path image timeout(float s) expect_suites
      expect_banner accel firmware memory("256M") memory_mib smp devices
Default set: tests/boot/cases/*.case (non-recursive, ISO cases only). Fixture
cases live in tests/boot/cases/fixtures/ and are run only by explicit path.
Case.image_problem() gives a "image not found: X; build it with Y" message.
CLI:  axv_case.py [--json] [--check-images] FILE_OR_DIR...   exit 0 ok, 1 invalid
"""
import json
import os
import re
import sys
from dataclasses import dataclass, asdict, field

NAME_RE = re.compile(r"^[A-Za-z0-9_.-]+$")
SUITE_RE = re.compile(r"^\S+$")
KEYS = {"name", "image", "timeout", "expect_suites", "expect_banner", "accel", "firmware", "memory", "smp", "devices",
        "expect_exit", "expect_result", "fail_marker",
        "serial_input", "serial_input_text", "input_after", "input_delay_ms", "input_control", "serial_input_key_ms"}
DEVICES = ("virtio-blk",)   # closed vocabulary of run.sh --device presets; never free-form QEMU args
VAR_RE = re.compile(r"\$\{([A-Za-z_][A-Za-z0-9_]*)(?::-([^}]*))?\}")
REQUIRED = {"name", "image"}


class CaseError(ValueError):
    pass


@dataclass
class Case:
    name: str
    image: str                      # absolute path
    timeout: float = 60.0
    expect_suites: list = field(default_factory=list)
    expect_banner: object = None   # str or None
    accel: str = "auto"
    firmware: str = "uefi"
    memory_mib: int = 256
    smp: int = 1
    devices: list = field(default_factory=list)
    expect_exit: object = None     # "debug" or None
    expect_result: object = None   # "fail" or None
    fail_marker: object = None     # str or None
    serial_input: object = None    # absolute path or None
    serial_input_text: object = None   # decoded str or None
    input_after: object = None     # str or None
    input_delay_ms: int = 200
    serial_input_key_ms: int = 0
    input_control: object = None   # str or None
    path: str = ""
    unresolved: list = field(default_factory=list)   # env vars unset in image

    @property
    def memory(self):
        return f"{self.memory_mib}M"

    source = property(lambda self: self.path)

    def image_problem(self):
        """None if the image exists, else a clear message with a build hint.

        Call before running a case; report the message as a harness error.
        """
        return image_problem(self.image, self.unresolved)

    def to_dict(self):
        return asdict(self)


def _int(key, val, lo, hi):
    if not re.fullmatch(r"[0-9]+", val):
        raise CaseError(f"{key}: not an integer: {val!r}")
    n = int(val)
    if not lo <= n <= hi:
        raise CaseError(f"{key}: {n} out of range {lo}..{hi}")
    return n


def _unescape(val):
    out, i = [], 0
    while i < len(val):
        c = val[i]
        if c == "\\" and i + 1 < len(val):
            n = val[i + 1]
            if n not in "nrt\\":
                raise CaseError(f"serial_input_text: bad escape \\{n}")
            out.append({"n": "\n", "r": "\r", "t": "\t", "\\": "\\"}[n])
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def _memory(val):
    m = re.fullmatch(r"([0-9]+)([MG]?)", val)
    if not m:
        raise CaseError(f"memory: bad value {val!r} (use 256, 256M or 1G)")
    n = int(m.group(1)) * (1024 if m.group(2) == "G" else 1)
    if not 16 <= n <= 65536:
        raise CaseError(f"memory: {n} MiB out of range 16..65536")
    return n


def _expand(val, unresolved):
    def rep(m):
        v = os.environ.get(m.group(1))
        if v:
            return v
        if m.group(2) is not None:
            return m.group(2)
        unresolved.append(m.group(1))
        return m.group(0)
    return VAR_RE.sub(rep, val)


def parse_case(text, source="<string>", base_dir=None):
    raw = {}
    for lineno, line in enumerate(text.splitlines(), 1):
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        if "=" not in s:
            raise CaseError(f"{source}:{lineno}: expected key=value, got {s!r}")
        key, val = (p.strip() for p in s.split("=", 1))
        if key not in KEYS:
            raise CaseError(f"{source}:{lineno}: unknown key {key!r}")
        if key in raw:
            raise CaseError(f"{source}:{lineno}: duplicate key {key!r}")
        raw[key] = val
    missing = REQUIRED - raw.keys()
    if missing:
        raise CaseError(f"{source}: missing required key(s): {', '.join(sorted(missing))}")
    try:
        if not NAME_RE.match(raw["name"]):
            raise CaseError(f"name: invalid {raw['name']!r}")
        if not raw["image"]:
            raise CaseError("image: empty")
        unresolved = []
        image = _expand(raw["image"], unresolved)
        if not os.path.isabs(image) and not unresolved:
            image = os.path.join(base_dir or os.getcwd(), image)
        image = os.path.normpath(image)
        if image == "/dev" or image.startswith("/dev/"):
            raise CaseError(f"image: device paths are forbidden: {image}")
        suites = [x.strip() for x in raw.get("expect_suites", "").split(",") if x.strip()]
        for s in suites:
            if not SUITE_RE.match(s):
                raise CaseError(f"expect_suites: bad suite name {s!r}")
        accel = raw.get("accel", "auto")
        if accel not in ("kvm", "tcg", "auto"):
            raise CaseError(f"accel: must be kvm, tcg or auto, got {accel!r}")
        firmware = raw.get("firmware", "uefi")
        if firmware not in ("uefi", "bios"):
            raise CaseError(f"firmware: must be uefi or bios, got {firmware!r}")
        if firmware == "uefi" and image.lower().endswith(".img"):
            raise CaseError("image: BIOS boot sector images need firmware=bios "
                            f"(got .img image {image!r} with firmware=uefi)")
        devices = []
        if "devices" in raw:
            devices = [x.strip() for x in raw["devices"].split(",")]
            for d in devices:
                if d not in DEVICES:
                    raise CaseError(f"devices: unknown device {d!r}; allowed: {', '.join(DEVICES)}"
                                    if d else f"devices: empty entry in {raw['devices']!r}; allowed: {', '.join(DEVICES)}")
            dup = sorted({d for d in devices if devices.count(d) > 1})
            if dup:
                raise CaseError(f"devices: duplicate {', '.join(dup)}")
        expect_exit = raw.get("expect_exit")
        if expect_exit is not None and expect_exit != "debug":
            raise CaseError(f"expect_exit: only 'debug' is allowed, got {expect_exit!r}")
        expect_result = raw.get("expect_result")
        if expect_result is not None and expect_result != "fail":
            raise CaseError(f"expect_result: only 'fail' is allowed, got {expect_result!r}")
        fail_marker = raw.get("fail_marker")
        if fail_marker is not None and not fail_marker:
            raise CaseError("fail_marker: must not be empty")
        if expect_result == "fail" and fail_marker is None:
            raise CaseError("expect_result=fail requires fail_marker")
        if fail_marker is not None and expect_result != "fail":
            raise CaseError("fail_marker requires expect_result=fail")
        sin, sit = raw.get("serial_input"), raw.get("serial_input_text")
        if sin is not None and sit is not None:
            raise CaseError("serial_input and serial_input_text are mutually exclusive")
        if sin == "" or sit == "":
            raise CaseError("serial_input/serial_input_text: empty")
        after = raw.get("input_after")
        if (sin is not None or sit is not None) and not after:
            raise CaseError("serial_input needs input_after (input is never sent blindly)")
        if after is not None and sin is None and sit is None:
            raise CaseError("input_after needs serial_input or serial_input_text")
        if ("input_delay_ms" in raw or "serial_input_key_ms" in raw) and sin is None and sit is None:
            raise CaseError("input_delay_ms needs serial_input or serial_input_text")
        sin_abs = None
        if sin is not None:
            sin_abs = sin if os.path.isabs(sin) else os.path.join(base_dir or os.getcwd(), sin)
            sin_abs = os.path.normpath(sin_abs)
            if sin_abs == "/dev" or sin_abs.startswith("/dev/"):
                raise CaseError(f"serial_input: device paths are forbidden: {sin_abs}")
        text = None
        if sit is not None:
            text = _unescape(sit)
            if not text.endswith(("\n", "\r")):
                text += "\n"
        if (sin is not None or sit is not None) and expect_exit != "debug":
            raise CaseError("serial_input needs expect_exit=debug (QEMU buffers the chardev log, so the run must end "
                            "by the guest's isa-debug-exit, not by watching the log)")
        ctl = raw.get("input_control")
        if ctl is not None:
            if not ctl:
                raise CaseError("input_control: must not be empty")
            if sin is None and sit is None:
                raise CaseError("input_control needs serial_input or serial_input_text")
            if not raw.get("expect_banner") or expect_exit != "debug" or raw.get("expect_suites"):
                raise CaseError("input_control needs expect_banner and expect_exit=debug (and no expect_suites)")
            if expect_result is not None:
                raise CaseError("input_control and expect_result are mutually exclusive")
        if not (raw.get("expect_banner") or suites or expect_result == "fail"):
            raise CaseError("nothing to judge: need expect_banner, expect_suites, "
                            "or expect_result=fail with fail_marker")
        return Case(
            expect_exit=expect_exit, expect_result=expect_result, fail_marker=fail_marker,
            devices=devices,
            serial_input=sin_abs, serial_input_text=text, input_after=after, input_control=ctl,
            serial_input_key_ms=_int("serial_input_key_ms", raw["serial_input_key_ms"], 0, 1000) if "serial_input_key_ms" in raw else 0,
            input_delay_ms=_int("input_delay_ms", raw["input_delay_ms"], 0, 10000) if "input_delay_ms" in raw else 200,
            name=raw["name"], image=image,
            timeout=float(_int("timeout", raw["timeout"], 1, 3600)) if "timeout" in raw else 60.0,
            expect_suites=suites, expect_banner=raw.get("expect_banner") or None, unresolved=unresolved, accel=accel, firmware=firmware,
            memory_mib=_memory(raw["memory"]) if "memory" in raw else 256,
            smp=_int("smp", raw["smp"], 1, 64) if "smp" in raw else 1,
            path=source,
        )
    except CaseError as e:
        raise CaseError(f"{source}: {e}") from None


FIXTURES_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")


def image_problem(image, unresolved=()):
    if unresolved:
        return f"image path uses unset variable(s): {', '.join(unresolved)}; export them (e.g. AXV_ISO=path/to/axiovarn.iso)"
    if os.path.exists(image):
        return None
    if os.path.commonpath([os.path.abspath(image), FIXTURES_DIR]) == FIXTURES_DIR:
        hint = "tests/boot/fixtures/build.sh"
    else:
        hint = "`make iso` or scripts/mkiso.sh"
    return f"image not found: {image}; build it with {hint}"


def load_case(path):
    with open(path, encoding="utf-8") as f:
        case = parse_case(f.read(), source=path, base_dir=os.path.dirname(os.path.abspath(path)))
    stem = os.path.splitext(os.path.basename(path))[0]
    if case.name != stem:
        raise CaseError(f"{path}: name {case.name!r} must equal file stem {stem!r}")
    return case


def load_dir(directory):
    names = sorted(n for n in os.listdir(directory) if n.endswith(".case"))
    cases = [load_case(os.path.join(directory, n)) for n in names]
    seen = set()
    for c in cases:
        if c.name in seen:
            raise CaseError(f"duplicate case name {c.name!r}")
        seen.add(c.name)
    return cases


def load_cases(targets):
    if isinstance(targets, str):
        targets = [targets]
    cases = []
    for t in targets:
        cases += load_dir(t) if os.path.isdir(t) else [load_case(t)]
    names = [c.name for c in cases]
    for n in set(names):
        if names.count(n) > 1:
            raise CaseError(f"duplicate case name {n!r}")
    return sorted(cases, key=lambda c: c.name)


def main(argv):
    as_json = "--json" in argv
    check = "--check-images" in argv
    targets = [a for a in argv if not a.startswith("--")]
    if not targets:
        targets = [os.path.join(os.path.dirname(os.path.abspath(__file__)), "cases")]
    cases, bad = [], 0
    try:
        cases = load_cases(targets)
    except (CaseError, OSError) as e:
        print(f"ERROR {e}", file=sys.stderr)
        return 1
    for c in cases:
        if c.unresolved:
            print(f"WARN {c.path}: unset variable(s): {', '.join(c.unresolved)}", file=sys.stderr)
            if check:
                bad += 1
    if check:
        for c in cases:
            msg = None if c.unresolved else c.image_problem()
            if msg:
                print(f"ERROR {c.path}: {msg}", file=sys.stderr)
                bad += 1
    if as_json:
        print(json.dumps([c.to_dict() for c in cases], indent=2))
    else:
        for c in cases:
            print(f"{c.name}: image={c.image} timeout={c.timeout}s accel={c.accel} "
                  f"dev={','.join(c.devices) or '-'} fw={c.firmware} mem={c.memory_mib}M smp={c.smp} suites={','.join(c.expect_suites) or '-'} "
                  f"banner={c.expect_banner!r}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
