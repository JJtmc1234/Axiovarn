# SPDX-License-Identifier: MIT
"""T038 W05: verifyimage.py host tests on small SPARSE IMAGE FILES built with sgdisk and mtools.
Host-tested only (no QEMU). Includes corrupted images: bad GPT CRC, missing BOOTX64.EFI, truncated
ESP, plus refusals. Missing sgdisk/mtools fails loudly (never skips). Scratch: ~/.cache/axiovarn/scratch."""
import json, os, shutil, struct, subprocess, sys, tempfile, unittest
import _paths
import verifyimage as V

MIB = 1 << 20
for tool in ("sgdisk", "mformat", "mcopy", "mdir", "mtype"):
    if not shutil.which(tool):
        raise RuntimeError(f"required tool missing: {tool} (a missing tool fails, it does not skip)")
ESP_OFF = 4096 * 512
ROOT_T = "7F25C547-6C7D-4307-8637-B347D81CE3BA"
MARKER = b"AXIOVARN-ROOTFS\0placeholder=1\nversion=1\nlabel=axiovarn-root\n"
TAIL = b"AXV-ROOTFS-END!!"


def cli(script, *args, text=False):
    """Run verifyimage.py as a script: no cwd on the path (-P), overlay dirs (pre-merge siblings) via PYTHONPATH."""
    env = dict(os.environ, PYTHONPATH=os.pathsep.join(_paths.DIRS))
    return subprocess.run([sys.executable, "-B", "-P", script, *args], capture_output=True, text=text, env=env)


def sh(*a, **k):
    subprocess.run(a, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **k)


def build(path, esp_files=True, esp_mib=34, rootfs_mib=8, bios=True):
    """Fake stage-1 layout: p1 BIOSBOOT 1 MiB, p2 ESP at LBA 4096, p3 ROOT. Image FILE only."""
    total = (1 + esp_mib + 1 + rootfs_mib + 2) * MIB
    with open(path, "wb") as f:
        f.truncate(total)
        f.seek(0x10000)
        f.write(b"AXIOVARN-IMAGE-V1\n")
    sh("sgdisk", "-U", "11111111-2222-3333-4444-555555555555",
       "-n", "1:2048:+1M", "-t", "1:ef02", "-c", "1:BIOSBOOT",
       "-n", f"2:0:+{esp_mib}M", "-t", "2:ef00", "-c", "2:ESP",
       "-n", f"3:0:+{rootfs_mib}M", "-t", f"3:{ROOT_T}", "-c", "3:ROOT", path)
    off = ESP_OFF
    sh("mformat", "-i", f"{path}@@{off}", "-F", "-T", str(esp_mib * MIB // 512), "-v", "AXESP", "::")
    d = os.path.dirname(path)
    src = os.path.join(d, "src")
    os.makedirs(src, exist_ok=True)
    files = {"BOOTX64.EFI": b"MZ" + b"\0" * 100, "limine.conf": b"timeout: 0\n",
             "kernel.elf": b"\x7fELF" + b"\0" * 60, "limine-bios.sys": b"x" * 64}
    for n, c in files.items():
        with open(os.path.join(src, n), "wb") as f:
            f.write(c)
    mc = lambda *a: sh("mcopy", "-i", f"{path}@@{off}", *a)
    for dd in ("EFI", "EFI/BOOT", "boot", "boot/limine"):
        sh("mmd", "-i", f"{path}@@{off}", "::" + dd)
    if esp_files:
        mc(os.path.join(src, "BOOTX64.EFI"), "::EFI/BOOT/BOOTX64.EFI")
        mc(os.path.join(src, "limine.conf"), "::boot/limine/limine.conf")
        mc(os.path.join(src, "kernel.elf"), "::boot/kernel.elf")
        mc(os.path.join(src, "limine-bios.sys"), "::boot/limine/limine-bios.sys")
    if bios:
        sh("limine", "bios-install", path, "1")   # real limine output on the scratch image file
    # rootfs: partition 3 starts after ESP and BIOSBOOT
    r0 = (4096 + esp_mib * 2048) * 512
    with open(path, "r+b") as f:
        f.seek(r0)
        f.write(MARKER)
        f.seek(r0 + rootfs_mib * MIB - 16)
        f.write(TAIL)
    return path


class T(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.d = tempfile.mkdtemp(prefix="axv-w05-", dir=os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")))
        cls.good = build(os.path.join(cls.d, "good.img"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.d, ignore_errors=True)

    def copy(self, name):
        p = os.path.join(self.d, name)
        shutil.copyfile(self.good, p)
        return p

    def run_v(self, p, **k):
        rep, _ = V.verify(p, **k)
        return rep

    def failed(self, rep):
        return {c["id"]: c["reason"] for c in rep.checks if not c["ok"]}

    def test_good_passes(self):
        rep = self.run_v(self.good)
        self.assertTrue(rep.ok, self.failed(rep))
        ids = {c["id"] for c in rep.checks}
        for need in ("path", "image_marker", "pmbr", "gpt_primary_crc", "gpt_backup", "esp_fat",
                     "esp_file:EFI/BOOT/BOOTX64.EFI", "esp_file:boot/kernel.elf", "rootfs_marker", "rootfs_tail"):
            self.assertIn(need, ids)

    def test_bad_primary_array_crc(self):
        p = self.copy("crc.img")
        with open(p, "r+b") as f:
            f.seek(1024 + 56)       # entry 1 name: first UTF-16 char changes, array CRC no longer matches
            f.write(b"Z")
        self.assertIn("gpt_primary_crc", self.failed(self.run_v(p)))

    def test_bad_header_crc(self):
        p = self.copy("hcrc.img")
        with open(p, "r+b") as f:
            f.seek(512 + 48)        # last_usable byte, header CRC mismatch
            b = f.read(1)
            f.seek(512 + 48)
            f.write(bytes([b[0] ^ 1]))
        r = self.failed(self.run_v(p))
        self.assertTrue("gpt_primary_crc" in r or "gpt_primary" in r, r)

    def test_bad_backup_crc(self):
        p = self.copy("bcrc.img")
        sz = os.path.getsize(p)
        with open(p, "r+b") as f:
            f.seek(sz - 512 + 60)
            f.write(b"\xaa")
        self.assertIn("gpt_backup", self.failed(self.run_v(p)))

    def test_no_gpt(self):
        p = self.copy("nogpt.img")
        with open(p, "r+b") as f:
            f.seek(512)
            f.write(b"\0" * 512)
        self.assertIn("gpt_primary", self.failed(self.run_v(p)))

    def test_missing_bootx64(self):
        p = self.copy("nobootx64.img")
        sh("mdel", "-i", f"{p}@@{ESP_OFF}", "::EFI/BOOT/BOOTX64.EFI")
        f = self.failed(self.run_v(p))
        self.assertIn("esp_file:EFI/BOOT/BOOTX64.EFI", f)
        self.assertEqual(len(f), 1, f)

    def test_empty_bootx64_and_wrong_magic(self):
        p = self.copy("emptyefi.img")
        off = ESP_OFF
        src = os.path.join(self.d, "empty")
        open(src, "wb").close()
        sh("mcopy", "-o", "-i", f"{p}@@{off}", src, "::EFI/BOOT/BOOTX64.EFI")
        self.assertIn("esp_file:EFI/BOOT/BOOTX64.EFI", self.failed(self.run_v(p)))
        junk = os.path.join(self.d, "junk")
        with open(junk, "wb") as jf:
            jf.write(b"junkjunk")
        sh("mcopy", "-o", "-i", f"{p}@@{off}", junk, "::boot/kernel.elf")
        self.assertIn("esp_file:boot/kernel.elf", self.failed(self.run_v(p)))

    def test_empty_esp_no_files(self):
        p = build(os.path.join(self.d, "nofiles.img"), esp_files=False)
        f = self.failed(self.run_v(p))
        self.assertIn("esp_file:boot/limine/limine.conf", f)
        self.assertIn("esp_file:boot/kernel.elf", f)

    def test_esp_not_formatted(self):
        p = self.copy("nofat.img")
        with open(p, "r+b") as f:
            f.seek(ESP_OFF)
            f.write(b"\0" * 4096)
        self.assertIn("esp_fat", self.failed(self.run_v(p)))

    def test_truncated_image(self):
        p = self.copy("trunc.img")
        os.truncate(p, 4 * MIB)     # cuts the ESP and the backup GPT
        f = self.failed(self.run_v(p))
        self.assertIn("gpt_backup", f)
        self.assertIn("esp_partition", f)
        self.assertFalse(self.run_v(p).ok)

    def test_truncated_inside_fat(self):
        p = self.copy("trunc2.img")
        with open(p, "r+b") as f:       # zero the FAT area and root dir only: filesystem is cut
            f.seek(ESP_OFF + 512)
            f.write(b"\0" * (64 * 1024))
        self.assertFalse(self.run_v(p).ok)

    def test_rootfs_marker_wrong_or_missing(self):
        p = self.copy("nomarker.img")
        r0 = (4096 + 34 * 2048) * 512
        with open(p, "r+b") as f:
            f.seek(r0)
            f.write(b"\0" * 16)
        self.assertIn("rootfs_marker", self.failed(self.run_v(p)))
        q = self.copy("notail.img")
        with open(q, "r+b") as f:
            f.seek(r0 + 8 * MIB - 16)
            f.write(b"\0" * 16)
        self.assertIn("rootfs_tail", self.failed(self.run_v(q)))

    def test_wrong_type_guid_and_label(self):
        p = self.copy("types.img")
        sh("sgdisk", "-t", "3:8300", "-c", "2:BAD", p)
        f = self.failed(self.run_v(p))
        self.assertIn("rootfs_partition", f)
        self.assertIn("esp_partition", f)

    def test_missing_image_marker(self):
        p = self.copy("nomark.img")
        with open(p, "r+b") as f:
            f.seek(0x10000)
            f.write(b"\0" * 18)
        self.assertEqual(set(self.failed(self.run_v(p))), {"image_marker"})

    def test_fat_label(self):
        p = self.copy("label.img")
        sh("mlabel", "-i", f"{p}@@{ESP_OFF}", "::WRONG")
        self.assertEqual(set(self.failed(self.run_v(p))), {"esp_fat_label"})
        rep = self.run_v(self.good)
        self.assertIn("esp_fat_label", {c["id"] for c in rep.checks})
        self.assertTrue(rep.ok, self.failed(rep))
        self.assertTrue(self.run_v(p, layout={"esp_fat_label": None}).ok)

    def test_swapped_block_device_is_never_opened(self):
        """Spy on os.open. The image name is swapped for a block device between the name check and the open:
        fstat of the O_PATH fd reports S_IFBLK. Nothing but O_PATH may ever have opened the image path, and
        no /proc/self/fd reopen may happen."""
        import stat as st_, unittest.mock as mock
        real_open, real_fstat = os.open, os.fstat
        calls, pfds = [], set()
        target = os.path.realpath(self.good)

        def spy_open(path, flags, *a, **k):
            fd = real_open(path, flags, *a, **k)
            sp = os.fsdecode(path)
            if os.path.realpath(sp) == target or sp.startswith("/proc/self/fd/"):
                calls.append((sp, flags))
            if flags & os.O_PATH:
                pfds.add(fd)
            return fd

        def spy_fstat(fd):
            r = real_fstat(fd)
            if fd in pfds:
                fake = os.stat_result((st_.S_IFBLK | 0o660,) + tuple(r)[1:])
                return fake
            return r
        with mock.patch.object(os, "open", spy_open), mock.patch.object(os, "fstat", spy_fstat):
            rep, _ = V.verify(self.good)
        self.assertFalse(rep.ok)
        self.assertEqual([c["id"] for c in rep.checks], ["path"])
        self.assertTrue(calls, "image was never opened at all")
        for sp, fl in calls:
            self.assertTrue(fl & os.O_PATH, f"non-O_PATH open of {sp}")

    def test_normal_open_is_o_path_first_then_proc_fd(self):
        import unittest.mock as mock
        real_open = os.open
        seen = []

        def spy_open(path, flags, *a, **k):
            seen.append((os.fsdecode(path), flags))
            return real_open(path, flags, *a, **k)
        with mock.patch.object(os, "open", spy_open):
            rep, _ = V.verify(self.good)
        self.assertTrue(rep.ok, self.failed(rep))
        target = os.path.realpath(self.good)
        named = [(p, f) for p, f in seen if os.path.realpath(p) == target and not p.startswith("/proc/self/fd/")]
        self.assertTrue(named)
        for p, f in named:
            self.assertTrue(f & os.O_PATH and f & os.O_NOFOLLOW, f"image opened by name without O_PATH|O_NOFOLLOW: {f:#x}")
        self.assertTrue(any(p.startswith("/proc/self/fd/") and not f & os.O_PATH for p, f in seen))

    def test_mtools_get_proc_fd_not_the_name(self):
        import unittest.mock as mock
        cmds = []
        real_popen = subprocess.Popen

        def spy(cmd, *a, **k):
            cmds.append((list(cmd), k.get("pass_fds")))
            return real_popen(cmd, *a, **k)
        with mock.patch.object(subprocess, "Popen", spy):
            rep, _ = V.verify(self.good)
        self.assertTrue(rep.ok, self.failed(rep))
        mt = [(c, pf) for c, pf in cmds if os.path.basename(c[0]) in ("mdir", "mtype")]
        self.assertTrue(mt)
        for cmd, pf in mt:
            self.assertTrue(cmd[2].startswith("/proc/self/fd/"), cmd)
            self.assertNotIn(self.good, " ".join(cmd))
            self.assertTrue(pf, "fd must be passed to the child")

    def test_small_esp_is_refused(self):
        p = self.copy("smallesp.img")
        sh("sgdisk", "-d", "2", "-n", "2:4096:+2M", "-t", "2:ef00", "-c", "2:ESP", p)
        f = self.failed(self.run_v(p))
        self.assertIn("esp_partition", f)
        self.assertIn("floor", f["esp_partition"])

    def test_path_injection_refused(self):
        for name in ("a@@b.img", "a:b.img", "x@@4096:y.img"):
            p = os.path.join(self.d, name)
            shutil.copyfile(self.good, p)
            rep = self.run_v(p)
            self.assertEqual([c["id"] for c in rep.checks], ["path"], name)
            self.assertFalse(rep.ok, name)
            os.remove(p)
        self.assertFalse(self.run_v(self.good + "\0x").ok)

    def test_bios_code_missing_or_altered(self):
        BIOS = ESP_OFF - MIB          # BIOSBOOT partition starts at 1 MiB, ESP at 2 MiB
        cases = {
            "zeroed MBR code": ("bios_mbr_code", 0, b"\0" * 440),
            "zeroed stage2": ("bios_stage2", MIB, b"\0" * MIB),
        }
        for name, (want, off, data) in cases.items():
            p = self.copy("bios.img")
            with open(p, "r+b") as f:
                f.seek(off)
                f.write(data)
            self.assertEqual(set(self.failed(self.run_v(p))), {want}, name)
            os.remove(p)

    def test_single_stray_byte_does_not_pass(self):
        for name, off, want in (("mbr first byte", 0, "bios_mbr_code"), ("mbr byte 200", 200, "bios_mbr_code"),
                                ("mbr byte 439", 439, "bios_mbr_code"), ("stage2 byte 0", MIB, "bios_stage2"),
                                ("stage2 byte 5000", MIB + 5000, "bios_stage2"), ("stage2 last byte", 2 * MIB - 1, "bios_stage2")):
            p = self.copy("stray.img")
            with open(p, "r+b") as f:
                f.seek(off)
                b = f.read(1)
                f.seek(off)
                f.write(bytes([b[0] ^ 0x01]))
            self.assertEqual(set(self.failed(self.run_v(p))), {want}, name)
            os.remove(p)

    def test_old_fake_bytes_do_not_pass(self):
        p = build(os.path.join(self.d, "fakebios.img"), bios=False)
        with open(p, "r+b") as f:        # plausible-looking but not limine's bytes
            f.write(b"\xeb\x3c\x90FAKEBIOS")
            f.seek(MIB)
            f.write(b"FAKE-STAGE2" * 8)
        self.assertEqual(set(self.failed(self.run_v(p))), {"bios_mbr_code", "bios_stage2"})
        os.remove(p)

    def test_no_limine_binary_fails(self):
        bindir = os.path.join(self.d, "onlymtools")
        os.makedirs(bindir, exist_ok=True)
        for tool in ("mdir", "mtype"):
            dst = os.path.join(bindir, tool)
            if not os.path.lexists(dst):
                os.symlink(shutil.which(tool), dst)
        old = os.environ["PATH"]
        os.environ["PATH"] = bindir
        try:
            self.assertIsNone(shutil.which("limine"))
            rep = self.run_v(self.good)
        finally:
            os.environ["PATH"] = old
        self.assertEqual(set(self.failed(rep)), {"bios_mbr_code", "bios_stage2"})
        self.assertIn("limine not found", self.failed(rep)["bios_mbr_code"])

    def test_reference_scratch_removed_and_image_untouched(self):
        import glob, hashlib
        root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        before = set(glob.glob(os.path.join(root, "axv-verify-*")))
        with open(self.good, "rb") as f:
            h = hashlib.sha256(f.read()).hexdigest()
        self.run_v(self.good)
        with open(self.good, "rb") as f:
            self.assertEqual(h, hashlib.sha256(f.read()).hexdigest())
        self.assertEqual(before, set(glob.glob(os.path.join(root, "axv-verify-*"))))

    def test_no_bios_boot(self):
        p = self.copy("nobios.img")
        sh("sgdisk", "-d", "1", p)
        self.assertIn("bios_boot_partition", self.failed(self.run_v(p)))

    def test_refuses_dev_symlink_dir_missing(self):
        for bad in ("/dev/null", "/dev/zero", "/proc/self/mem", self.d, os.path.join(self.d, "nope")):
            rep = self.run_v(bad)
            self.assertFalse(rep.ok, bad)
            self.assertEqual([c["id"] for c in rep.checks], ["path"])
        ln = os.path.join(self.d, "link.img")
        os.symlink(self.good, ln)
        self.assertFalse(self.run_v(ln).ok)
        fifo = os.path.join(self.d, "fifo")
        os.mkfifo(fifo)
        self.assertFalse(self.run_v(fifo).ok)

    def test_tool_missing_fails_not_skips(self):
        old = os.environ["PATH"]
        os.environ["PATH"] = "/nonexistent"
        try:
            rep = self.run_v(self.good)
        finally:
            os.environ["PATH"] = old
        self.assertFalse(rep.ok)
        self.assertIn("esp_fat", self.failed(rep))

    def test_image_not_modified(self):
        import hashlib
        def h():
            with open(self.good, "rb") as fh:
                return hashlib.sha256(fh.read()).hexdigest()
        a = h()
        self.run_v(self.good)
        self.assertEqual(a, h())

    def test_cli_exit_codes_and_json(self):
        v = _paths.find("verifyimage.py")
        r = cli(v, self.good, "--json", text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(json.loads(r.stdout)["verdict"], "PASS")
        bad = self.copy("cli-bad.img")
        sh("mdel", "-i", f"{bad}@@{ESP_OFF}", "::boot/kernel.elf")
        r = cli(v, bad, "--json", text=True)
        self.assertEqual(r.returncode, 1)
        d = json.loads(r.stdout)
        self.assertEqual(d["failed"], ["esp_file:boot/kernel.elf"])
        self.assertEqual(cli(v).returncode, 2)
        self.assertEqual(cli(v, "/dev/null").returncode, 1)

    def test_layout_override(self):
        rep = self.run_v(self.good, layout={"esp_files": {"EFI/BOOT/BOOTX64.EFI": "MZ", "nothere": ""}})
        self.assertIn("esp_file:nothere", self.failed(rep))


class SiblingDrift(unittest.TestCase):
    """Constants and a real image against W01 mkimage, W02 espdeploy, W03 rootfs_placeholder (all in
    tools/installer once integrated). The modules are imported directly: a missing module is a FAILURE,
    never a skip. Before the merge, put the sibling tools/installer dirs in AXIOVARN_INSTALLER_TOOLS."""

    def test_constants_match_espdeploy_and_rootfs(self):
        import espdeploy, rootfs_placeholder as R
        L = V.LAYOUT
        self.assertEqual(L["esp_type_guid"].upper(), espdeploy.ESP_GUID.upper())
        self.assertEqual(L["bios_boot_type_guid"].upper(), espdeploy.BIOS_BOOT_GUID.upper())
        self.assertEqual(L["esp_fat_label"], espdeploy.ESP_LABEL)
        self.assertEqual(L["rootfs_type_guid"].upper(), R.ROOT_TYPE_GUID.upper())
        self.assertEqual(L["rootfs_name"], R.GPT_NAME)
        self.assertEqual(L["rootfs_index"], R.INDEX)
        self.assertEqual(L["rootfs_marker"].encode("latin-1"), R.header_block()[:len(R.MAGIC + R.TEXT)])
        self.assertEqual(L["rootfs_tail"].encode(), R.SENTINEL)

    def test_real_mkimage_build_passes_and_matrix_fails_right(self):
        import espdeploy
        mk = _paths.find("mkimage.py")
        scratch = tempfile.mkdtemp(prefix="axv-w05-pipe-", dir=os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")))
        try:
            img = os.path.join(scratch, "real.img")
            k = os.path.join(scratch, "kernel.elf")
            with open(k, "wb") as f:
                f.write(b"\x7fELF" + b"\0" * 60)
            conf = os.path.join(scratch, "limine.conf")
            with open(conf, "w") as f:
                f.write("timeout: 0\n")
            p = subprocess.run([sys.executable, "-I", mk, "build", img, "--kernel", k, "--limine-conf", conf,
                                "--esp-mib", str(espdeploy.MIN_ESP >> 20), "--root-mib", "8", "--json"],
                               capture_output=True, text=True, cwd=os.path.dirname(mk))
            self.assertEqual(p.returncode, 0, p.stderr)
            rep, _ = V.verify(img)
            self.assertTrue(rep.ok, {c["id"]: c["reason"] for c in rep.checks if not c["ok"]})
            lay = json.loads(p.stdout)
            esp = [x for x in lay["partitions"] if x["name"] == "ESP"][0]
            root = [x for x in lay["partitions"] if x["name"] == "ROOT"][0]
            # one corruption at a time on copies of the real image; each must FAIL with exactly the named check
            def wr(off, data):
                def f(q):
                    with open(q, "r+b") as h:
                        h.seek(off)
                        h.write(data)
                return f
            esp_spec = f"{{}}@@{esp['start_byte']}"
            cases = [
                ("gpt_primary_crc", wr(512 + 48, b"\x01")),
                ("gpt_backup", wr(os.path.getsize(img) - 512 + 60, b"\xaa")),
                ("image_marker", wr(0x10000, b"\0" * 18)),
                ("bios_mbr_code", wr(0, b"\0" * 440)),
                ("bios_stage2", wr(1 << 20, b"\0" * (1 << 20))),
                ("esp_file:boot/kernel.elf", lambda q: sh("mdel", "-i", esp_spec.format(q), "::boot/kernel.elf")),
                ("esp_file:EFI/BOOT/BOOTX64.EFI", lambda q: sh("mdel", "-i", esp_spec.format(q), "::EFI/BOOT/BOOTX64.EFI")),
                ("esp_file:boot/limine/limine.conf", lambda q: sh("mdel", "-i", esp_spec.format(q), "::boot/limine/limine.conf")),
                ("esp_fat", wr(esp["start_byte"], b"\0" * 512)),
                ("esp_fat_label", lambda q: sh("mlabel", "-i", esp_spec.format(q), "::WRONG")),
                ("rootfs_marker", wr(root["start_byte"], b"\0" * 16)),
                ("rootfs_tail", wr(root["start_byte"] + root["size_bytes"] - 16, b"\0" * 16)),
            ]
            for want, mutate in cases:
                q = os.path.join(scratch, "neg.img")
                shutil.copyfile(img, q)
                mutate(q)
                rep, _ = V.verify(q)
                self.assertEqual([c["id"] for c in rep.checks if not c["ok"]], [want], want)
                os.remove(q)
        finally:
            shutil.rmtree(scratch, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
