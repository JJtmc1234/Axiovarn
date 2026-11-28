# SPDX-License-Identifier: MIT
"""Host-only tests for tools/installer/fakenvram.py (no real efivars, no disks)."""
import os, shutil, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer"))
from fakenvram import FakeNvram, NvramError


class T(unittest.TestCase):
    def setUp(self):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))  # scratch rule: never /tmp
        os.makedirs(base, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="nvram-", dir=base)
        self.addCleanup(shutil.rmtree, self.d, ignore_errors=True)
        self.p = os.path.join(self.d, "nvram.json")
        self.n = FakeNvram(self.p)
        self.n.seed_foreign(0, "Windows Boot Manager", "ESP-A", "\\EFI\\Microsoft\\Boot\\bootmgfw.efi")
        self.n.seed_foreign(1, "ubuntu", "ESP-A", "\\EFI\\ubuntu\\shimx64.efi")
        self.n.seed_foreign(3, "UEFI Shell", "FW", "shell.efi")

    def test_refuses_real_efivars(self):
        for bad in ("/sys/firmware/efi/efivars/x", "/dev/nvme0n1", "/proc/x"):
            with self.assertRaises(NvramError):
                FakeNvram(bad)

    def test_add_uses_unused_number_and_preserves_foreign(self):
        before, order = self.n.foreign_snapshot(), self.n.foreign_order()
        num = self.n.add_entry("Axiovarn", "ESP-A", "\\EFI\\axiovarn\\BOOTX64.EFI")
        self.assertEqual(num, 2)  # gap reused only if unused, never 0/1/3
        self.assertEqual(self.n.foreign_snapshot(), before)
        self.assertEqual(self.n.foreign_order(), order)
        self.assertNotIn(num, self.n.order)  # default: BootOrder untouched (INV-30)
        self.n.add_entry("Axiovarn2", "ESP-A", "y", first=True)  # only after owner prompt
        self.assertEqual(self.n.foreign_order(), order)

    def test_remove_only_owned(self):
        num = self.n.add_entry("Axiovarn", "ESP-A", "\\EFI\\axiovarn\\BOOTX64.EFI")
        with self.assertRaises(NvramError):
            self.n.remove_entry(0, owned={0})       # foreign, even if listed
        with self.assertRaises(NvramError):
            self.n.remove_entry(num, owned=set())   # ours but not in manifest
        self.assertTrue(self.n.remove_entry(num, owned={num}))
        self.assertEqual(sorted(self.n.entries), [0, 1, 3])

    def test_write_failure_leaves_foreign_untouched(self):
        before = self.n.foreign_snapshot()
        self.n.fail_after = 1
        with self.assertRaises(NvramError):
            self.n.add_entry("Axiovarn", "ESP-A", "x")
        self.assertEqual(self.n.foreign_snapshot(), before)

    def test_quirk_drop_order_detected_by_verify(self):
        n = FakeNvram(os.path.join(self.d, "q.json"), quirks={"drop_order"})
        num = n.add_entry("Axiovarn", "ESP-A", "x", first=True)
        self.assertNotIn(num, n.order)   # installer must read back and fall back to the removable path

    def test_quirk_prune_missing(self):
        n = FakeNvram(os.path.join(self.d, "r.json"), quirks={"prune_missing"})
        num = n.add_entry("Axiovarn", "ESP-A", "x")
        n.firmware_prune(existing_files=set())
        self.assertNotIn(num, n.entries)

    def test_persistence_roundtrip(self):
        self.n.add_entry("Axiovarn", "ESP-A", "x"); self.n.save()
        m = FakeNvram(self.p)
        self.assertEqual(m.entries, self.n.entries)
        self.assertEqual(m.order, self.n.order)


if __name__ == "__main__":
    unittest.main()
