# SPDX-License-Identifier: MIT
"""axfixture: build a signed local ax repository with a THROWAWAY key (host tests only).

Python 3 stdlib plus the tools in tools/ax. Needs the `openssl` CLI (axtrust). Never touches
the host root; all output lives under a scratch directory (default
~/.cache/axiovarn/ax-tests, override AX_TEST_TMP; callers remove their own dir).

    fx = Fixture()                       # makes <scratch>/axfix-XXXX with key, keyring, repo base
    fx.publish([("hello", "1.0-1")])     # build, sign, index, sign index; may be called again
    fx.publish([("hello", "1.1-1")])     # (a later call adds packages and bumps the serial)
    fx.run_ax("--root", fx.root, ... )   # run tools/ax/axclient.py, returns CompletedProcess
    fx.cleanup()

Layout produced:
    fx.base      repository base: <base>/<channel>/<repo>/<arch>/  (pass as --repo)
    fx.keyring   keys directory with the throwaway public key trusted as role root (--keyring)
    fx.root      an empty directory for `ax init` (not initialised by the fixture)
    fx.env       environment for the client: AX_ALLOW_HOST_OPENSSL=1, AX_VERIFY_BACKEND=openssl

publish(pkgs, channel="stable", repo="core", arch="x86_64", config="greeting = <ver>\n",
        sign=True, expires=None)
    pkgs: list of (name, version) or (name, version, {"depends": "a, b", "config": "text", "scripts": {"post-install": "#!/bin/sh\nexit 1\n"}}).
    expires: INDEX.meta Expires (YYYY-MM-DDTHH:MM:SSZ), e.g. a past date for expiry tests.
    Each package ships /usr/bin/<name> and /etc/<name>.conf (declared in AXCONFIG).
    Returns the arch directory. sign=False leaves packages and index unsigned.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.environ.get("AX_TOOLS_DIR") or os.path.join(HERE, "..", "..", "tools", "ax")
TOOLS = os.path.abspath(TOOLS)
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

INFO = ("Format: 1\nName: %s\nVersion: %s\nArch: %s\nSummary: test package\nLicense: MIT\n"
        "Maintainer: Test <t@example.invalid>\n")


def scratch_base():
    base = os.environ.get("AX_TEST_TMP") or os.path.join(os.path.expanduser("~"), ".cache", "axiovarn", "ax-tests")
    os.makedirs(base, exist_ok=True)
    return base


def tool(name, *args):
    r = subprocess.run([sys.executable, "-I", os.path.join(TOOLS, name + ".py")] + list(args),
                       capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError("%s %s failed (%d): %s%s" % (name, " ".join(args), r.returncode, r.stdout, r.stderr))
    return r.stdout


class Fixture(object):
    def __init__(self, tmp=None):
        import axtrust
        self.axtrust = axtrust
        self.tmp = tmp or tempfile.mkdtemp(prefix="axfix-", dir=scratch_base())
        self.priv = os.path.join(self.tmp, "key.pem")
        self.pub = os.path.join(self.tmp, "key.pub")
        self.keyring = os.path.join(self.tmp, "keys")
        self.base = os.path.join(self.tmp, "repo")
        self.root = os.path.join(self.tmp, "root")
        os.makedirs(self.base)
        os.makedirs(self.root)
        self.keyid = axtrust.generate_key(self.priv)
        axtrust.export_public(self.priv, self.pub)
        axtrust.Keyring(self.keyring).add_trusted(self.pub, "throwaway test key", "root")
        self.env = dict(os.environ, AX_ALLOW_HOST_OPENSSL="1", AX_VERIFY_BACKEND="openssl")
        self._n = 0

    def publish(self, pkgs, channel="stable", repo="core", arch="x86_64", config=None, sign=True, expires=None):
        d = os.path.join(self.base, channel, repo, arch)
        os.makedirs(d, exist_ok=True)
        for p in pkgs:
            name, ver = p[0], p[1]
            opts = p[2] if len(p) > 2 else {}
            self._n += 1
            src = os.path.join(self.tmp, "src-%d-%s-%s" % (self._n, name, ver))
            os.makedirs(os.path.join(src, "root", "usr", "bin"))
            os.makedirs(os.path.join(src, "root", "etc"))
            text = INFO % (name, ver, arch)
            if opts.get("depends"):
                text += "Depends: %s\n" % opts["depends"]
            with open(os.path.join(src, "AXINFO"), "w") as f:
                f.write(text)
            exe = os.path.join(src, "root", "usr", "bin", name)
            with open(exe, "w") as f:
                f.write("#!/bin/sh\necho %s %s\n" % (name, ver))
            os.chmod(exe, 0o755)
            with open(os.path.join(src, "root", "etc", name + ".conf"), "w") as f:
                conf = opts.get("config", config)
                f.write((conf if conf is not None else "greeting = %s\n" % ver).replace("<ver>", ver))
            for hook, body in (opts.get("scripts") or {}).items():
                os.makedirs(os.path.join(src, "scripts"), exist_ok=True)
                hp = os.path.join(src, "scripts", hook)
                with open(hp, "w") as f:
                    f.write(body)
                os.chmod(hp, 0o755)
            with open(os.path.join(src, "AXCONFIG"), "w") as f:
                f.write("/etc/%s.conf\n" % name)
            out = tool("axpkg", "build", src, "-o", d).strip().splitlines()[-1]
            if sign:
                self.axtrust.sign_file(out, self.priv)
            shutil.rmtree(src, True)
        extra = ["--expires", expires] if expires else []
        tool("axrepo", "index", d, "--repo", repo, "--channel", channel, "--arch", arch, *extra)
        if sign:
            tool("axrepo", "sign", d, "--key", self.priv)
        return d

    def run_ax(self, *args, env=None, **kw):
        e = dict(self.env)
        e.update(env or {})
        return subprocess.run([sys.executable, "-I", os.path.join(TOOLS, "axclient.py")] + list(args),
                              capture_output=True, text=True, env=e, **kw)

    def cleanup(self):
        shutil.rmtree(self.tmp, True)
