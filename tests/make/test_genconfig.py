# SPDX-License-Identifier: MIT
import os, subprocess, sys, tempfile, time, unittest
G = os.path.join(os.path.dirname(__file__), '..', '..', 'scripts', 'genconfig.py')

def run(cfg, build, *extra):
    return subprocess.run([sys.executable, G, '--config', cfg, '--mk', os.path.join(build, 'config.mk'), '--header', os.path.join(build, 'generated', 'ax', 'autoconf.h'), *extra],
                          capture_output=True, text=True)

class T(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.cfg = os.path.join(self.d, '.config')
        self.b = os.path.join(self.d, 'build')
        self.h = os.path.join(self.b, 'generated', 'ax', 'autoconf.h')
        self.mk = os.path.join(self.b, 'config.mk')

    def w(self, s):
        open(self.cfg, 'w').write(s)

    def test_outputs(self):
        self.w('# c\nCONFIG_A=y\n# CONFIG_B is not set\nCONFIG_C=n\nCONFIG_N=0x10\nCONFIG_S="a\\"b\\\\c"\n')
        self.assertEqual(run(self.cfg, self.b).returncode, 0)
        h = open(self.h).read(); mk = open(self.mk).read()
        self.assertIn('#define CONFIG_A 1\n', h)
        self.assertIn('/* CONFIG_B is not set */', h)
        self.assertNotIn('#define CONFIG_C', h)
        self.assertIn('#define CONFIG_N 16\n', h)
        self.assertIn('#define CONFIG_S "a\\"b\\\\c"\n', h)
        self.assertIn('CONFIG_B=n\n', mk)
        self.assertIn('CONFIG_A=y\n', mk)

    def test_staleness(self):
        self.w('CONFIG_A=y\n')
        run(self.cfg, self.b)
        self.assertEqual(run(self.cfg, self.b, '--check').returncode, 0)
        self.w('CONFIG_A=n\n')
        self.assertEqual(run(self.cfg, self.b, '--check').returncode, 1)
        run(self.cfg, self.b)
        self.assertEqual(run(self.cfg, self.b, '--check').returncode, 0)
        self.assertNotIn('#define CONFIG_A', open(self.h).read())

    def test_unchanged_content_keeps_mtimes(self):
        self.w('CONFIG_A=y\n')
        run(self.cfg, self.b)
        old = time.time() - 100
        for p in (self.h, self.mk):
            os.utime(p, (old, old))
        self.w('CONFIG_A=y\n# comment only\n')
        self.assertEqual(run(self.cfg, self.b).returncode, 0)
        for p in (self.h, self.mk):
            self.assertEqual(int(os.stat(p).st_mtime), int(old))

    def test_errors(self):
        for bad in ['CONFIG_A=maybe\n', 'FOO=y\n', 'CONFIG_A=y\nCONFIG_A=n\n', 'CONFIG_S="x\n', 'CONFIG_a=y\n']:
            self.w(bad)
            r = run(self.cfg, self.b)
            self.assertEqual(r.returncode, 2, bad)
            self.assertIn('genconfig: error', r.stderr)
        os.remove(self.cfg)
        self.assertEqual(run(self.cfg, self.b).returncode, 2)

    def test_c_compiles(self):
        self.w('CONFIG_A=y\nCONFIG_N=5\nCONFIG_S="hi"\n')
        run(self.cfg, self.b)
        src = os.path.join(self.d, 't.c')
        open(src, 'w').write('#include "ax/autoconf.h"\nint main(void){return CONFIG_A+CONFIG_N-6+(CONFIG_S[0]!=104);}\n')
        r = subprocess.run(['cc', '-I', os.path.join(self.b, 'generated'), '-include', 'ax/autoconf.h', src, '-o', os.path.join(self.d, 't')], capture_output=True, text=True)
        if r.returncode and 'not found' in r.stderr + 'x':
            self.skipTest('no cc')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(subprocess.run([os.path.join(self.d, 't')]).returncode, 0)



class Hardening(unittest.TestCase):
    """Review fixes M3-M5, m4-m6 (L02-W13)."""

    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.cfg = os.path.join(self.d, '.config')
        self.mk = os.path.join(self.d, 'c.mk')
        self.h = os.path.join(self.d, 'c.h')

    def gen(self, text, *extra, cwd=None):
        with open(self.cfg, 'w', encoding='utf-8') as f:
            f.write(text)
        return subprocess.run([sys.executable, G, '--config', self.cfg, '--mk', self.mk, '--header', self.h, *extra],
                              capture_output=True, text=True, cwd=cwd)

    def make_value(self, name):
        mf = os.path.join(self.d, 'Makefile')
        with open(mf, 'w') as f:
            f.write('include %s\nall:\n\t@printf "%%s" \'$(%s)\' > %s/out\n' % (self.mk, name, self.d))
        r = subprocess.run(['make', '-s', '-f', mf], capture_output=True, text=True, cwd=self.d)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout + r.stderr, open(os.path.join(self.d, 'out')).read()

    def test_m3_make_does_not_execute_or_mangle(self):
        marker = os.path.join(self.d, 'PWNED')
        for raw in ['x$(shell touch %s)y' % marker, 'a#b', 'p$$q', 'a\\#b', 'a\\\\#b', '$(info HI)', '${shell touch %s}' % marker, 'tail\\']:
            esc = raw.replace('\\', '\\\\').replace('"', '\\"')
            self.assertEqual(self.gen('CONFIG_S="%s"\n' % esc).returncode, 0, raw)
            out, val = self.make_value('CONFIG_S')
            self.assertFalse(os.path.exists(marker), raw)
            self.assertNotIn('HI', out, raw)
            # make sees the value with the C-style escapes of config.mk (quotes kept), but no expansion happened
            expect = '"' + raw.replace('\\', '\\\\') + '"'
            self.assertEqual(val, expect, raw)

    def test_m4_bare_output_names(self):
        with open(self.cfg, 'w') as f:
            f.write('CONFIG_A=y\n')
        r = subprocess.run([sys.executable, G, '--config', '.config', '--mk', 'c.mk', '--header', 'c.h'],
                           capture_output=True, text=True, cwd=self.d)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(os.path.exists(os.path.join(self.d, 'c.mk')))
        self.assertTrue(os.path.exists(os.path.join(self.d, 'c.h')))

    def test_m5_umask_respected(self):
        old = os.umask(0o022)
        try:
            self.assertEqual(self.gen('CONFIG_A=y\n').returncode, 0)
        finally:
            os.umask(old)
        for p in (self.mk, self.h):
            self.assertEqual(os.stat(p).st_mode & 0o777, 0o644)

    def test_m4_m5_m6_clear_errors_rc2(self):
        for text, frag in [('CONFIG_A=010\n', 'leading zeros'),
                           ('CONFIG_A=-007\n', 'leading zeros'),
                           ('CONFIG_A=99999999999999999999999\n', 'out of range'),
                           ('CONFIG_A=-9223372036854775809\n', 'out of range'),
                           ('CONFIG_A=18446744073709551616\n', 'out of range')]:
            r = self.gen(text)
            self.assertEqual(r.returncode, 2, text)
            self.assertIn('genconfig: error:', r.stderr)
            self.assertIn(frag, r.stderr)
            self.assertNotIn('Traceback', r.stderr)
        with open(self.cfg, 'wb') as f:
            f.write(b'CONFIG_S="\xff\xfe"\n')
        r = subprocess.run([sys.executable, G, '--config', self.cfg, '--mk', self.mk, '--header', self.h],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)
        self.assertIn('genconfig: error:', r.stderr)
        self.assertIn('UTF-8', r.stderr)
        self.assertNotIn('Traceback', r.stderr)

    def test_int_edges_ok(self):
        self.assertEqual(self.gen('CONFIG_Z=0\nCONFIG_N=-5\nCONFIG_H=0xffffffff80000000\nCONFIG_M=18446744073709551615\n').returncode, 0)
        h = open(self.h).read()
        self.assertIn('#define CONFIG_Z 0\n', h)
        self.assertIn('#define CONFIG_N -5\n', h)
        self.assertIn('#define CONFIG_H 18446744071562067968ULL\n', h)
        self.assertIn('#define CONFIG_M 18446744073709551615ULL\n', h)

    def test_trigraph_safe_c11(self):
        self.assertEqual(self.gen('CONFIG_T="a??/b???/c??=d?"\nCONFIG_N=18446744073709551615\n').returncode, 0)
        src = os.path.join(self.d, 't.c')
        with open(src, 'w') as f:
            f.write('#include <string.h>\n#include "c.h"\nint main(void){return strcmp(CONFIG_T,"a\\?\\?/b\\?\\?\\?/c\\?\\?=d\\?")!=0 || CONFIG_N != 18446744073709551615ULL;}\n')
        r = subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-I', self.d, src, '-o', os.path.join(self.d, 't')],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(subprocess.run([os.path.join(self.d, 't')]).returncode, 0)

    def test_check_rc_distinct_from_error(self):
        self.assertEqual(self.gen('CONFIG_A=y\n').returncode, 0)
        self.assertEqual(self.gen('CONFIG_A=n\n', '--check').returncode, 1)
        self.assertEqual(self.gen('CONFIG_A=010\n', '--check').returncode, 2)

    def test_m7_control_char_before_hex_digit(self):
        # "\x09b" in C would be the single byte 0x9b; octal escapes must not swallow the next char
        vals = ['\tb', '\x01a', '\x7fF', 'a\x1fe9', '\t\t0']
        lines = ''.join('CONFIG_V%d="%s"\n' % (i, v) for i, v in enumerate(vals))
        self.assertEqual(self.gen(lines).returncode, 0)
        src = os.path.join(self.d, 't.c')
        chk = ' || '.join('strcmp(CONFIG_V%d, "%s") != 0' % (i, ''.join('\\%03o' % ord(c) if ord(c) < 32 or ord(c) == 127 else c for c in v))
                          for i, v in enumerate(vals))
        with open(src, 'w') as f:
            f.write('#include <string.h>\n#include "c.h"\nint main(void){return %s;}\n' % chk)
        r = subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-I', self.d, src, '-o', os.path.join(self.d, 't')],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(subprocess.run([os.path.join(self.d, 't')]).returncode, 0)
        # also check byte-exactly via the real header: print the lengths
        p = os.path.join(self.d, 'l.c')
        with open(p, 'w') as f:
            f.write('#include <string.h>\n#include "c.h"\nint main(void){return !(sizeof(CONFIG_V0)==3 && CONFIG_V0[0]==9 && CONFIG_V0[1]==98 && (unsigned char)CONFIG_V2[0]==127 && CONFIG_V2[1]==70);}\n')
        subprocess.run(['cc', '-I', self.d, p, '-o', os.path.join(self.d, 'l')], check=True)
        self.assertEqual(subprocess.run([os.path.join(self.d, 'l')]).returncode, 0)

    def test_n5_sorted_and_order_independent(self):
        self.assertEqual(self.gen('CONFIG_B=y\nCONFIG_A2=3\nCONFIG_A=n\nCONFIG_A_1=y\nCONFIG_C="x"\n').returncode, 0)
        mk1, h1 = open(self.mk).read(), open(self.h).read()
        names = [l.split('=')[0] for l in mk1.splitlines() if l.startswith('CONFIG_')]
        self.assertEqual(names, sorted(names))  # byte order: A, A2, A_1, B, C
        self.assertEqual(names, ['CONFIG_A', 'CONFIG_A2', 'CONFIG_A_1', 'CONFIG_B', 'CONFIG_C'])
        old = time.time() - 100
        for p in (self.mk, self.h):
            os.utime(p, (old, old))
        self.assertEqual(self.gen('CONFIG_C="x"\nCONFIG_A_1=y\nCONFIG_A=n\nCONFIG_A2=3\nCONFIG_B=y\n').returncode, 0)
        self.assertEqual((open(self.mk).read(), open(self.h).read()), (mk1, h1))
        for p in (self.mk, self.h):
            self.assertEqual(int(os.stat(p).st_mtime), int(old))
        self.assertEqual(self.gen('CONFIG_C="x"\nCONFIG_A_1=y\nCONFIG_A=n\nCONFIG_A2=3\nCONFIG_B=y\n', '--check').returncode, 0)


if __name__ == '__main__':
    unittest.main()
