# SPDX-License-Identifier: MIT
"""Unit tests for guard.py. Fake paths only: nothing here opens, reads or
writes any real device. Fake device nodes are simulated by patching guard._stat.
Run: python3 -m unittest tests/boot/test_guard.py   (from the repo root)
  or: cd tests/boot && python3 -m unittest test_guard
"""
import builtins
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import guard  # noqa: E402

Q = 'qemu-system-x86_64'
# Names that do not exist on any machine; still start with /dev to test rules.
FAKE_NVME = '/dev/axv-fake-nvme9n1'
FAKE_SD = '/dev/axv-fake-sdz'


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = os.path.realpath(self.tmp.name)
        self.img = os.path.join(self.d, 'disk.img')
        with open(self.img, 'wb') as f:
            f.write(b'\0' * 512)

    @staticmethod
    def _hl(argv):
        # most tests are about disks: give them a valid headless display
        if any(a.lstrip('-') in ('display', 'nographic') for a in argv):
            return list(argv)
        return ['-display', 'none', *argv]

    def bad(self, *argv, **kw):
        r = guard.check([Q, *self._hl(argv)], **kw)
        self.assertTrue(r, 'expected rejection for %r' % (argv,))
        return r

    def ok(self, *argv, **kw):
        r = guard.check([Q, *self._hl(argv)], **kw)
        self.assertEqual(r, [], 'expected accept for %r, got %r' % (argv, r))


class Headless(Base):
    def test_missing_display_rejected(self):
        r = guard.check([Q, '-m', '64'])
        self.assertTrue(any('headless' in m for m in r), r)
        self.assertTrue(guard.check([Q]))

    def test_display_none_and_nographic_ok(self):
        self.assertEqual(guard.check([Q, '-display', 'none']), [])
        self.assertEqual(guard.check([Q, '--display', 'none']), [])
        self.assertEqual(guard.check([Q, '-nographic']), [])
        self.assertEqual(guard.check([Q, '-display', 'none', '-nographic']), [])

    def test_gui_displays_rejected(self):
        for v in ('gtk', 'sdl', 'spice-app', 'cocoa', 'curses', 'egl-headless',
                  'vnc=:0', 'dbus', 'gtk,gl=on', 'none,x=y', ''):
            with self.subTest(v=v):
                self.assertTrue(guard.check([Q, '-display', v]))

    def test_gui_even_with_headless_present(self):
        self.assertTrue(guard.check([Q, '-display', 'none', '-display', 'gtk']))
        self.assertTrue(guard.check([Q, '-nographic', '-display', 'sdl']))
        self.assertTrue(guard.check([Q, '-display', 'gtk', '-display', 'none']))

    def test_remote_display_options_rejected(self):
        for o in (('-vnc', ':1'), ('-vnc', 'none'), ('-spice', 'port=5900,disable-ticketing=on'),
                  ('-sdl',), ('-curses',), ('-gtk',)):
            with self.subTest(o=o):
                self.assertTrue(guard.check([Q, '-display', 'none', *o]))
                self.assertTrue(guard.check([Q, '-nographic', *o]))

    def test_display_missing_value(self):
        self.assertTrue(guard.check([Q, '-nographic', '-display']))

    def test_vga_is_not_a_window(self):
        self.assertEqual(guard.check([Q, '-display', 'none', '-vga', 'std']), [])


class Semihosting(Base):
    def test_semihosting_rejected_with_clear_message(self):
        for o in (('-semihosting',), ('--semihosting',),
                  ('-semihosting-config', 'enable=on,target=native'),
                  ('-semihosting-config', 'enable=off'),
                  ('-semihosting=on',), ('-M', 'virt,semihosting=on'),
                  ('-machine', 'virt,semihosting'), ('-SEMIHOSTING',)):
            with self.subTest(o=o):
                r = self.bad(*o)
                self.assertTrue(any('semihosting' in m for m in r), r)


class Aarch64(Base):
    def setUp(self):
        super().setUp()
        self.cache = os.path.join(self.d, 'cache', 'axv')
        os.makedirs(self.cache)
        self.kernel = os.path.join(self.d, 'Image')
        self.dtb = os.path.join(self.d, 'virt.dtb')
        for f in (self.kernel, self.dtb):
            open(f, 'wb').close()

    def argv(self, serial=None, machine='virt', **kw):
        a = ['qemu-system-aarch64', '-M', machine, '-cpu', 'cortex-a57', '-m', '128M',
             '-display', 'none',
             '-serial', serial or 'file:' + os.path.join(self.cache, 'serial.log'),
             '-kernel', kw.get('kernel', self.kernel), '-no-reboot']
        if kw.get('dtb'):
            a += ['-dtb', self.dtb]
        return a

    def test_accepted(self):
        self.assertEqual(guard.check(self.argv()), [])
        self.assertEqual(guard.check(self.argv(machine='virt,virtualization=on')), [])
        self.assertEqual(guard.check(self.argv(dtb=True)), [])

    def test_serial_dev_null_accepted(self):
        self.assertEqual(guard.check(self.argv(serial='file:/dev/null')), [])
        self.assertEqual(guard.check(self.argv(serial='/dev/null')), [])

    def test_dev_null_only_as_output_sink(self):
        self.assertTrue(guard.check(self.argv(kernel='/dev/null')))
        self.assertTrue(guard.check(self.argv() + ['-drive', 'file=/dev/null,readonly=on']))
        self.assertTrue(guard.check(self.argv() + ['-dtb', '/dev/null']))
        self.assertTrue(guard.check(self.argv(serial='file:/dev/null,mux=on')))
        self.assertTrue(guard.check(self.argv(serial='file:/dev/null/../sda')))
        self.assertTrue(guard.check(self.argv(serial='file:/dev/zero')))
        self.assertTrue(guard.check(self.argv(serial='/dev/axv-fake-ttyS9')))

    def test_dev_null_must_really_be_null_device(self):
        class S:  # a "null" node that is not char 1:3
            st_mode = stat.S_IFBLK | 0o600
            st_rdev = os.makedev(259, 0)
        with mock.patch.object(guard, '_stat', lambda p, *a, **k: S()):
            self.assertTrue(guard.check(self.argv(serial='file:/dev/null')))

    def test_kernel_dev_zero_rejected(self):
        self.assertTrue(guard.check(self.argv(kernel='/dev/zero')))

    def test_display_missing_rejected(self):
        a = self.argv()
        i = a.index('-display')
        del a[i:i + 2]
        r = guard.check(a)
        self.assertTrue(any('headless' in m for m in r), r)

    def test_semihosting_rejected(self):
        r = guard.check(self.argv() + ['-semihosting'])
        self.assertTrue(any('semihosting' in m for m in r), r)
        self.assertTrue(guard.check(self.argv() + ['-semihosting-config', 'enable=on,target=native']))


class DevicePaths(Base):
    def test_dev_nvme_and_sd(self):
        for p in (FAKE_NVME, FAKE_SD, '/dev/nvme0n1', '/dev/nvme1n1p2',
                  '/dev/sda', '/dev/disk/by-id/nvme-FAKE_DISK_FAKE0000SERIAL',
                  '/dev/mapper/x', '/dev/loop0', '/dev/null', '/dev/kvm', '/dev'):
            with self.subTest(p=p):
                self.bad('-drive', 'file=%s,format=raw,readonly=on' % p)
                self.bad('-hda', p)
                self.bad('-cdrom', p)
                self.bad('-kernel', p)

    def test_dev_in_any_option(self):
        self.bad('-serial', 'file:' + FAKE_SD)
        self.bad('-chardev', 'serial,id=c,path=' + FAKE_SD)
        self.bad('-object', 'x,path=' + FAKE_SD)
        self.bad('-drive', 'file.driver=file,file.filename=' + FAKE_NVME + ',readonly=on')

    def test_dotdot_and_double_slash(self):
        self.bad('-hda', '/var/../dev/axv-fake-x')
        self.bad('-hda', '//dev//axv-fake-x')
        self.bad('-hda', '/dev/./axv-fake-x')

    def test_relative_path_into_dev(self):
        with mock.patch.object(guard, '_realpath', lambda p: os.path.normpath(p)):
            self.bad('-hda', '../dev/axv-fake-x', cwd='/srv')
            self.bad('-hda', 'axv-fake-x', cwd='/dev')

    def test_symlink_to_device_path(self):
        link = os.path.join(self.d, 'innocent.img')
        os.symlink(FAKE_NVME, link)  # dangling now, but nvme names swap
        r = self.bad('-drive', 'file=%s,readonly=on' % link)
        self.assertTrue(any('resolves to' in m for m in r), r)

    def test_symlink_chain_and_dir_symlink(self):
        a, b = os.path.join(self.d, 'a'), os.path.join(self.d, 'b')
        os.symlink(FAKE_SD, a)
        os.symlink(a, b)
        self.bad('-hda', b)
        os.symlink('/dev', os.path.join(self.d, 'devdir'))
        self.bad('-hda', os.path.join(self.d, 'devdir', 'axv-fake'))

    def test_symlink_to_safe_file_ok(self):
        link = os.path.join(self.d, 'ok.img')
        os.symlink(self.img, link)
        self.ok('-drive', 'file=%s,format=raw,readonly=on' % link)

    def test_fake_block_node_outside_dev(self):
        real = guard._stat

        def fake(p, *a, **k):
            if os.path.basename(p) == 'mknodded.img':
                class S:
                    st_mode = stat.S_IFBLK | 0o660
                return S()
            return real(p, *a, **k)
        with mock.patch.object(guard, '_stat', fake):
            self.bad('-drive', 'file=%s,readonly=on' % os.path.join(self.d, 'mknodded.img'))

    def test_fake_char_node_outside_dev(self):
        real = guard._stat

        def fake(p, *a, **k):
            if p.endswith('chr.img'):
                class S:
                    st_mode = stat.S_IFCHR | 0o660
                return S()
            return real(p, *a, **k)
        with mock.patch.object(guard, '_stat', fake):
            self.bad('-hda', os.path.join(self.d, 'chr.img'))

    def test_proc_fd(self):
        self.bad('-hda', '/proc/self/fd/3')
        self.bad('-drive', 'file=/proc/1/fd/4,readonly=on')

    def test_prefixes(self):
        self.bad('-drive', 'file=fat:' + FAKE_SD + ',readonly=on')
        self.bad('-drive', 'file=nbd:unix:%s,readonly=on' % FAKE_SD)
        self.bad('-drive', 'file=nvme://0000:01:00.0/1,readonly=on')
        self.bad('-drive', 'file=json:{"driver":"file","filename":"%s"}' % FAKE_SD)
        self.bad('-drive', r'file=json:{"filename":"\/dev\/axv-fake"}')
        self.bad('-drive', 'file=json:{"driver":"file","filename":"/var/x"}')

    def test_no_false_positive_for_dev_substring(self):
        d = os.path.join(self.d, 'dev')
        os.mkdir(d)
        img = os.path.join(d, 'x.img')
        open(img, 'wb').close()
        self.ok('-drive', 'file=%s,readonly=on' % img)
        self.ok('-name', 'device-tests', '-m', '256')


class Writable(Base):
    def test_writable_drive_rejected(self):
        self.bad('-drive', 'file=%s,format=raw' % self.img)
        self.bad('-drive', 'file=%s,format=raw,readonly=off' % self.img)
        self.bad('-drive', 'file=%s,readonly=1' % self.img)
        self.bad('-hda', self.img)
        self.bad('-fda', self.img)
        self.bad('-hdb', self.img, '-hda', self.img)
        self.bad('-mtdblock', self.img)
        self.bad('-pflash', self.img)

    def test_readonly_ok(self):
        for v in ('on', 'true', 'yes', 'y', 'ON'):
            self.ok('-drive', 'file=%s,format=raw,readonly=%s' % (self.img, v))
        self.ok('-drive', 'if=virtio,file=%s,readonly=on,format=raw' % self.img)

    def test_snapshot(self):
        self.ok('-snapshot', '-hda', self.img)
        self.ok('-drive', 'file=%s,snapshot=on' % self.img)
        self.ok('-drive', 'file=%s,snapshot=true' % self.img)
        self.ok('-drive', 'file=%s,snapshot=yes' % self.img)
        self.ok('-hda', self.img, '-snapshot')

    def test_snapshot_needs_regular_file(self):
        # the run.sh --device virtio-blk shape
        self.ok('-drive', 'if=none,id=vd0,file=%s,format=raw,snapshot=on' % self.img)
        link = os.path.join(self.d, 'link.img')
        os.symlink(self.img, link)
        self.ok('-drive', 'if=none,id=vd0,file=%s,format=raw,snapshot=on' % link)  # symlink to a regular file
        self.bad('-drive', 'if=none,file=%s,snapshot=on' % self.d)  # directory
        self.bad('-drive', 'if=none,file=%s,snapshot=on' % os.path.join(self.d, 'missing.img'))
        self.bad('-drive', 'if=none,file=nbd:localhost:10809,snapshot=on')
        fifo = os.path.join(self.d, 'fifo')
        os.mkfifo(fifo)
        self.bad('-drive', 'if=none,file=%s,snapshot=on' % fifo)
        self.bad('-snapshot', '-hda', self.d)

    def test_snapshot_never_rescues_a_device(self):
        dl = os.path.join(self.d, 'to-dev')
        os.symlink(FAKE_NVME, dl)
        for f in (FAKE_NVME, '/dev/null', dl):
            self.bad('-drive', 'if=none,file=%s,format=raw,snapshot=on' % f)
            self.bad('-snapshot', '-hda', f)

    def test_explicit_snapshot_off_overrides_global(self):
        self.bad('-snapshot', '-drive', 'file=%s,snapshot=off' % self.img)

    def test_contradictory_keys(self):
        self.bad('-drive', 'file=%s,readonly=on,readonly=off' % self.img)
        self.bad('-drive', 'file=%s,readonly=off,readonly=on' % self.img)
        self.bad('-drive', 'file=%s,snapshot=on,snapshot=off' % self.img)

    def test_cdrom(self):
        self.ok('-cdrom', self.img)
        self.ok('-drive', 'file=%s,media=cdrom' % self.img)
        self.ok('-drive', 'file=%s,media=cdrom,readonly=on' % self.img)

    def test_missing_value(self):
        self.bad('-drive')
        self.bad('-hda')

    def test_blockdev(self):
        self.ok('-blockdev', 'driver=file,node-name=f,filename=%s,read-only=on' % self.img)
        self.bad('-blockdev', 'driver=file,node-name=f,filename=%s' % self.img)
        self.bad('-blockdev', 'driver=file,node-name=f,filename=%s,read-only=off' % self.img)
        # global -snapshot does not cover -blockdev
        self.bad('-snapshot', '-blockdev', 'driver=file,node-name=f,filename=%s' % self.img)
        self.bad('-blockdev', 'driver=file,filename=%s,read-only=on,read-only=off' % self.img)
        self.bad('-blockdev', 'driver=host_device,node-name=f,filename=%s,read-only=on' % FAKE_NVME)

    def test_double_dash_option_form(self):
        self.bad('--drive', 'file=%s' % self.img)
        self.bad('--hda', self.img)
        self.ok('--snapshot', '--hda', self.img)

    def test_comma_escape(self):
        weird = os.path.join(self.d, 'we,ird.img')
        open(weird, 'wb').close()
        self.ok('-drive', 'file=%s,readonly=on' % weird.replace(',', ',,'))
        self.bad('-drive', 'file=%s' % weird.replace(',', ',,'))


class Pflash(Base):
    def setUp(self):
        super().setUp()
        self.run_dir = os.path.join(self.d, 'run')
        os.mkdir(self.run_dir)
        self.vars = os.path.join(self.run_dir, 'OVMF_VARS.fd')
        open(self.vars, 'wb').close()
        self.code = os.path.join(self.d, 'OVMF_CODE.fd')
        open(self.code, 'wb').close()

    def test_typical_ovmf_ok(self):
        self.ok('-drive', 'if=pflash,format=raw,unit=0,readonly=on,file=' + self.code,
                '-drive', 'if=pflash,format=raw,unit=1,file=' + self.vars,
                rw_dirs=[self.run_dir])

    def test_vars_outside_run_dir_rejected(self):
        outside = os.path.join(self.d, 'VARS_outside.fd')
        open(outside, 'wb').close()
        self.bad('-drive', 'if=pflash,format=raw,unit=1,file=' + outside, rw_dirs=[self.run_dir])

    def test_vars_without_any_rw_dir_rejected(self):
        self.bad('-drive', 'if=pflash,format=raw,unit=1,file=' + self.vars)

    def test_rw_dir_prefix_trick(self):
        sib = self.run_dir + '-evil'
        os.mkdir(sib)
        f = os.path.join(sib, 'v.fd')
        open(f, 'wb').close()
        self.bad('-drive', 'if=pflash,unit=1,file=' + f, rw_dirs=[self.run_dir])

    def test_rw_dir_symlink_escape(self):
        os.symlink(FAKE_NVME, os.path.join(self.run_dir, 'VARS_link.fd'))
        self.bad('-drive', 'if=pflash,unit=1,file=' + os.path.join(self.run_dir, 'VARS_link.fd'),
                 rw_dirs=[self.run_dir])

    def test_rw_dir_does_not_unlock_normal_drive(self):
        self.bad('-drive', 'file=%s,format=raw' % os.path.join(self.run_dir, 'x.img'),
                 rw_dirs=[self.run_dir])
        self.bad('-hda', self.vars, rw_dirs=[self.run_dir])

    def test_pflash_snapshot_ok(self):
        self.ok('-drive', 'if=pflash,unit=1,snapshot=on,file=' + self.vars)


class Escapes(Base):
    def test_forbidden_options(self):
        for o in (('-readconfig', 'x.cfg'), ('-writeconfig', 'x.cfg'),
                  ('-set', 'drive.d.readonly=off'), ('-add-fd', 'fd=3,set=1'),
                  ('-usbdevice', 'disk:' + self.img)):
            with self.subTest(o=o):
                self.bad(*o)

    def test_passthrough_devices(self):
        self.bad('-device', 'usb-host,vendorid=0x1234,productid=0x5678')
        self.bad('-device', 'vfio-pci,host=0000:01:00.0')
        self.bad('-device', 'scsi-generic,drive=x')
        self.bad('-drive', 'driver=nvme,device=0000:01:00.0,namespace=1,readonly=on')
        self.bad('-drive', 'file.driver=nvme,file.device=0000:01:00.0,readonly=on')
        self.bad('-drive', 'driver=host_cdrom,filename=x,readonly=on')
        self.bad('-object', 'memory-backend-file,id=m,size=1M,mem-path=' + self.img)

    def test_emulated_nvme_controller_is_fine(self):
        self.ok('-drive', 'file=%s,if=none,id=d0,readonly=on' % self.img,
                '-device', 'nvme,serial=deadbeef,drive=d0')

    def test_fat_rw(self):
        self.bad('-drive', 'file=fat:rw:' + self.d)
        self.ok('-drive', 'file=fat:%s,readonly=on' % self.d)

    def test_shares(self):
        self.bad('-virtfs', 'local,path=%s,mount_tag=t,security_model=none' % self.d)
        self.bad('-fsdev', 'local,id=f,path=%s,security_model=none' % self.d)
        self.ok('-virtfs', 'local,path=%s,mount_tag=t,security_model=none,readonly=on' % self.d)

    def test_nul_byte(self):
        self.bad('-hda', self.img + '\0/dev/x')

    def test_empty_and_nonstring(self):
        self.assertTrue(guard.check([]))
        self.assertTrue(guard.check([Q, 5, '-display', 'none']))


class RealisticCommandLines(Base):
    def test_harness_style_ok(self):
        run = os.path.join(self.d, 'run')
        os.mkdir(run)
        vars_ = os.path.join(run, 'VARS.fd')
        code = os.path.join(self.d, 'CODE.fd')
        iso = os.path.join(self.d, 'axiovarn.iso')
        for p in (vars_, code, iso):
            open(p, 'wb').close()
        argv = [Q, '-machine', 'q35', '-m', '256M', '-smp', '2', '-display', 'none',
                '-no-reboot', '-serial', 'file:' + os.path.join(run, 'serial.log'),
                '-drive', 'if=pflash,format=raw,unit=0,readonly=on,file=' + code,
                '-drive', 'if=pflash,format=raw,unit=1,file=' + vars_,
                '-cdrom', iso,
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04',
                '-qmp', 'unix:%s/qmp.sock,server=on,wait=off' % run]
        self.assertEqual(guard.check(argv, rw_dirs=[run]), [])

    def test_same_but_with_one_nvme_smuggled(self):
        argv = [Q, '-display', 'none', '-m', '256M', '-cdrom', self.img,
                '-drive', 'file=%s,format=raw,if=none,id=x' % FAKE_NVME]
        self.assertTrue(guard.check(argv))


class NoSideEffects(Base):
    def test_check_never_opens_files(self):
        argv = [Q, '-display', 'none', '-drive', 'file=%s,readonly=on' % self.img, '-hda', FAKE_NVME,
                '-drive', 'file=%s,readonly=off' % self.img]
        with mock.patch.object(builtins, 'open', side_effect=AssertionError('open')), \
                mock.patch.object(os, 'open', side_effect=AssertionError('os.open')):
            self.assertTrue(guard.check(argv))

    def test_assert_safe(self):
        with self.assertRaises(guard.GuardError):
            guard.assert_safe([Q, '-display', 'none', '-hda', self.img])
        guard.assert_safe([Q, '-display', 'none', '-hda', self.img, '-snapshot'])


class Cli(Base):
    def run_cli(self, *args, env=None):
        e = dict(os.environ)
        e.pop('AXV_RUN_DIR', None)
        e.update(env or {})
        return subprocess.run([sys.executable, os.path.join(HERE, 'guard.py'), *args],
                              capture_output=True, text=True, env=e)

    def test_exit_codes(self):
        p = self.run_cli('--', Q, '-display', 'none', '-cdrom', self.img)
        self.assertEqual((p.returncode, p.stderr), (0, ''))
        p = self.run_cli('--', Q, '-display', 'none', '-hda', FAKE_NVME)
        self.assertEqual(p.returncode, 1)
        self.assertIn('REJECTED', p.stderr)
        p = self.run_cli()
        self.assertEqual(p.returncode, 2)
        p = self.run_cli('--', Q, '-cdrom', self.img)  # no headless display
        self.assertEqual(p.returncode, 1)
        self.assertIn('headless', p.stderr)

    def test_without_separator(self):
        self.assertEqual(self.run_cli(Q, '-display', 'none', '-hda', self.img).returncode, 1)
        self.assertEqual(self.run_cli(Q, '-display', 'none', '-hda', self.img, '-snapshot').returncode, 0)

    def test_rw_dir_option_and_env(self):
        run = os.path.join(self.d, 'run')
        os.mkdir(run)
        v = os.path.join(run, 'V.fd')
        open(v, 'wb').close()
        argv = [Q, '-display', 'none', '-drive', 'if=pflash,unit=1,file=' + v]
        self.assertEqual(self.run_cli(*argv).returncode, 1)
        self.assertEqual(self.run_cli('--rw-dir', run, '--', *argv).returncode, 0)
        self.assertEqual(self.run_cli(*argv, env={'AXV_RUN_DIR': run}).returncode, 0)



class Endpoints(Base):
    """Monitors, serial ports and NICs must not open host ports or let a process reach the monitor
    (finding S2-6 from L13-W04): only none, absolute unix:/file: paths or chardev:ID, no hostfwd."""
    Q = ['qemu-system-x86_64', '-display', 'none']

    def ok(self, *a):
        self.assertEqual(guard.check(self.Q + list(a)), [], a)

    def bad(self, *a):
        self.assertTrue(guard.check(self.Q + list(a)), a)

    def test_accepted(self):
        self.ok('-monitor', 'none')
        self.ok('-nic', 'none')
        self.ok('-nic', 'user')
        self.ok('-qmp', 'unix:/run/user/1000/axv.x/qmp.sock,server=on,wait=off')
        self.ok('-serial', 'file:/home/example/.cache/axiovarn/s.log')
        self.ok('-serial', 'chardev:axvser')

    def test_open_monitor_and_qmp_rejected(self):
        for v in ('tcp:0.0.0.0:4444,server,nowait', 'telnet:127.0.0.1:1,server', 'stdio', 'pty', 'mon:stdio',
                  'unix:relative.sock,server'):
            with self.subTest(v=v):
                self.bad('-monitor', v)
                self.bad('-qmp', v)
        self.bad('-mon', 'chardev=x')

    def test_serial_and_friends_rejected(self):
        for opt in ('-serial', '-debugcon', '-parallel'):
            for v in ('stdio', 'pty', 'tcp::1234,server', 'udp::1234', 'telnet::1,server', 'file:relative.log'):
                with self.subTest(opt=opt, v=v):
                    self.bad(opt, v)

    def test_network_exposure_rejected(self):
        self.bad('-netdev', 'user,id=n,hostfwd=tcp::2222-:22')
        self.bad('-nic', 'user,hostfwd=tcp::1-:2')
        self.bad('-nic', 'user,guestfwd=tcp:10.0.2.100:1-cmd:cat')
        self.bad('-nic', 'user,smb=/home')
        self.bad('-nic', 'user,tftp=/srv')
        for v in ('tap', 'tap,id=n', 'bridge', 'socket,listen=:1'):
            self.bad('-nic', v)
            self.bad('-netdev', v)
        self.bad('-net', 'user')

    def test_debug_and_migration_ports_rejected(self):
        self.bad('-gdb', 'tcp::1234')
        self.bad('-s')
        self.bad('-incoming', 'tcp:0:4444')

if __name__ == '__main__':
    unittest.main()
