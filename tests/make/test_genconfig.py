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

if __name__ == '__main__':
    unittest.main()
