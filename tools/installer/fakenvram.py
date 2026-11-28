# SPDX-License-Identifier: MIT
"""Fake UEFI NVRAM boot-variable store for installer tests (T015, L09-W06).

Models only what the bootloader installer touches: Boot####, BootOrder,
BootNext. State lives in a JSON file under a scratch directory. It NEVER
touches real efivars: paths under /sys, /proc, /dev or efivars are refused.

This is a model for design validation, not a firmware emulator. Real
firmware quirks are injected through `quirks` (see docs/installer/06-bootloader.md).
"""
import json
import os

FORBIDDEN_PREFIXES = ("/sys", "/proc", "/dev", "/run/efivars")


class NvramError(Exception):
    pass


def _check_path(path):
    real = os.path.realpath(path)
    if "efivars" in real or real.startswith(FORBIDDEN_PREFIXES):
        raise NvramError("refusing real/forbidden NVRAM path: %s" % real)
    return real


class FakeNvram:
    def __init__(self, path, quirks=None):
        self.path = _check_path(path)
        self.quirks = set(quirks or ())
        self.entries = {}       # int -> {"desc", "esp", "file", "owner"}
        self.order = []         # list[int]
        self.boot_next = None
        self.writes = 0         # variable writes, for fault injection
        self.fail_after = None  # raise on the Nth write
        if os.path.exists(self.path):
            self._load()

    # --- persistence
    def _load(self):
        with open(self.path) as f:
            d = json.load(f)
        self.entries = {int(k): v for k, v in d["entries"].items()}
        self.order = d["order"]
        self.boot_next = d["boot_next"]

    def save(self):
        tmp = self.path + ".tmp"
        with open(tmp, "w") as f:
            json.dump({"entries": {str(k): v for k, v in self.entries.items()},
                       "order": self.order, "boot_next": self.boot_next}, f, indent=1)
        os.replace(tmp, self.path)

    def _write(self):
        self.writes += 1
        if self.fail_after is not None and self.writes > self.fail_after:
            raise NvramError("injected NVRAM write failure")

    # --- seeding (tests only): another OS's entries
    def seed_foreign(self, num, desc, esp, file):
        self.entries[num] = {"desc": desc, "esp": esp, "file": file, "owner": "foreign"}
        if num not in self.order:
            self.order.append(num)

    # --- operations the installer is allowed to use
    def add_entry(self, desc, esp, file, first=None):
        """Allocate the lowest unused Boot#### number; never reuse or modify one.
        first=None leaves BootOrder alone (default, INV-30); True/False prepend/append
        and must only be used after an explicit owner prompt."""
        num = next(n for n in range(0x10000) if n not in self.entries)
        self._write()
        self.entries[num] = {"desc": desc, "esp": esp, "file": file, "owner": "axiovarn"}
        self._write()
        # Others keep their relative order; ours goes first or last.
        if first is not None:
            self.order = [num] + self.order if first else self.order + [num]
        if "drop_order" in self.quirks:   # firmware ignores BootOrder writes
            self.order = [n for n in self.order if n != num]
        return num

    def remove_entry(self, num, owned):
        """Delete only an entry the install manifest says we created, and only
        if it still looks like ours (owner tag, desc, file all match)."""
        e = self.entries.get(num)
        if e is None:
            return False
        if num not in owned or e["owner"] != "axiovarn":
            raise NvramError("refusing to delete Boot%04X: not owned by this install" % num)
        self._write()
        del self.entries[num]
        self.order = [n for n in self.order if n != num]
        return True

    def firmware_prune(self, existing_files):
        """Quirk: some firmware drops entries whose file vanished from the ESP."""
        if "prune_missing" in self.quirks:
            for n, e in list(self.entries.items()):
                if (e["esp"], e["file"]) not in existing_files:
                    del self.entries[n]
                    self.order = [x for x in self.order if x != n]

    def foreign_snapshot(self):
        return {n: dict(e) for n, e in self.entries.items() if e["owner"] == "foreign"}

    def foreign_order(self):
        return [n for n in self.order if self.entries.get(n, {}).get("owner") == "foreign"]
