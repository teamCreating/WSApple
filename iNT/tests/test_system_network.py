"""Verify system child processes under `iuwp --boot` inherit `--network` policy."""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent
sys.path.insert(0, str(TESTS))
import network as net_fixture

BUILD = Path(os.environ.get("IUWP_BUILD") or (ROOT / "build"))
HOST = Path(os.environ.get("IUWP_HOST") or (BUILD / "iuwp.exe"))

LAUNCHER_SOURCE = r"""
#include "calls.h"

static const char *env_value(char **envp, const char *key) {
    for (; *envp; ++envp) {
        const char *a = *envp, *b = key;
        while (*b && *a == *b) { ++a; ++b; }
        if (!*b && *a == '=') return a + 1;
    }
    return 0;
}

int main(int argc, char **argv, char **envp) {
    (void)argc;
    (void)argv;
    const char *path = env_value(envp, "NET_CHILD");
    const char *arg1 = env_value(envp, "NET_ARG1");
    const char *arg2 = env_value(envp, "NET_ARG2");
    if (!path || !arg1) return 2;
    char *child_argv[4] = {(char *)path, (char *)arg1, (char *)arg2, 0};
    char *child_env[1] = {0};
    unsigned pid = 0;
    int status = 0;
    if (call(244, (word)&pid, (word)path, 0, (word)child_argv, (word)child_env, 0) || pid != 2) return 3;
    if (call(400, pid, (word)&status, 0, 0, 0, 0) != pid) return 4;
    if (status & 0x7f) return 5;
    return (status >> 8) & 0xff;
}
"""


def find_zig():
    if env := os.environ.get("IUWP_ZIG"):
        path = Path(env)
        if path.is_file():
            return path
    if found := shutil.which("zig"):
        return Path(found)
    candidates = [
        Path(sys.executable).resolve().parents[1] / "Lib/site-packages/ziglang/zig.exe",
        ROOT / ".venv/Lib/site-packages/ziglang/zig.exe",
    ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None


def make_dyld_header(base=0x180000000, page=16384):
    buf = bytearray(page)
    buf[:16] = b"dyld_v1   arm64\0"
    struct.pack_into("<II", buf, 0x10, 0x200, 1)
    struct.pack_into("<QQ", buf, 0xE0, base, page * 64)
    struct.pack_into("<II", buf, 0x138, 0x400, 1)
    struct.pack_into("<QQQII", buf, 0x200, base, page, 0, 1, 1)
    struct.pack_into("<6QII", buf, 0x400, base, page, 0, 0, 0, 0, 1, 1)
    return buf


class SystemChildNetwork(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HOST.is_file():
            raise unittest.SkipTest(f"missing host binary: {HOST}")
        for name in ("linker-probe", "netcheck", "internet"):
            if not (BUILD / name).is_file():
                raise unittest.SkipTest(f"missing guest probe: {BUILD / name}")
        zig = find_zig()
        if zig is None:
            raise unittest.SkipTest("zig compiler not found (set IUWP_ZIG or use .venv with ziglang)")
        cls._tmpdir = tempfile.TemporaryDirectory()
        cls.tmp = Path(cls._tmpdir.name)
        cls.launcher = cls.tmp / "netspawn"
        src = cls.tmp / "netspawn.c"
        obj = cls.tmp / "netspawn.o"
        src.write_text(LAUNCHER_SOURCE, encoding="utf-8")
        darwin_lib = zig.parent / "lib/libc/darwin"
        subprocess.run(
            [
                zig, "cc", "-target", "aarch64-ios", "-c", "-O2",
                "-ffreestanding", "-mno-red-zone", "-fno-stack-protector",
                "-I", str(TESTS / "guest"), str(src), "-o", str(obj),
            ],
            check=True, capture_output=True, timeout=30,
        )
        subprocess.run(
            [
                zig, "build-exe", str(obj), "-target", "aarch64-ios",
                f"-L{darwin_lib}", "-fentry=_main", "-fno-compiler-rt",
                f"-femit-bin={cls.launcher}",
            ],
            check=True, capture_output=True, timeout=30,
        )

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "_tmpdir"):
            cls._tmpdir.cleanup()

    def setUp(self):
        tmp = self.enterContext(tempfile.TemporaryDirectory())
        self.root = Path(tmp) / "sysroot"
        dyld = self.root / "usr/lib/dyld"
        dyld.parent.mkdir(parents=True)
        dyld.write_bytes((BUILD / "linker-probe").read_bytes())
        cache = self.root / "System/Cryptexes/OS/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64"
        cache.parent.mkdir(parents=True)
        cache.write_bytes(make_dyld_header())
        sbin = self.root / "sbin"
        sbin.mkdir()
        (sbin / "launchd").write_bytes(self.launcher.read_bytes())
        (sbin / "netcheck").write_bytes((BUILD / "netcheck").read_bytes())
        (sbin / "internet").write_bytes((BUILD / "internet").read_bytes())

    def boot_child(self, child, arg1, arg2=None, *, network=None, divisor=None, trace=False):
        cmd = [str(HOST), "--boot", "--sysroot", str(self.root), "--timeout-ms", "10000"]
        if network is not None:
            cmd += ["--network", network]
        if divisor is not None:
            cmd += ["--boot-clock-divisor", str(divisor)]
        if trace:
            cmd.append("--trace")
        cmd += ["--guest-env", f"NET_CHILD={child}", "--guest-env", f"NET_ARG1={arg1}"]
        if arg2 is not None:
            cmd += ["--guest-env", f"NET_ARG2={arg2}"]
        return subprocess.run(cmd, capture_output=True, timeout=15)

    def test_default_and_offline_refuse_child_sockets(self):
        for network in (None, "off"):
            with self.subTest(network=network):
                p = self.boot_child("/sbin/netcheck", "off", network=network, trace=True)
                self.assertEqual((p.returncode, p.stdout), (0, b""), p.stderr)
                self.assertIn(b"pid=2 host-pid=", p.stderr)
        # In offline mode, loopback policy check fails because socket() returns -ENOSYS.
        p = self.boot_child("/sbin/netcheck", "policy", network="off")
        self.assertNotEqual(p.returncode, 0, p.stderr)

    def test_loopback_propagates_to_child_and_blocks_external(self):
        p = self.boot_child("/sbin/netcheck", "policy", network="loopback", trace=True)
        self.assertEqual((p.returncode, p.stdout), (0, b""), p.stderr)
        self.assertIn(b"pid=2 host-pid=", p.stderr)
        with net_fixture.server(b"ping\n", b"pong\n") as port:
            p = self.boot_child("/sbin/netcheck", "echo", port, network="loopback")
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"", b""))
        with net_fixture.server(net_fixture.HTTP, net_fixture.RESPONSE) as port:
            p = self.boot_child("/sbin/internet", port, network="loopback")
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"internet ok\n", b""))

    def test_client_propagates_to_child(self):
        with net_fixture.server(b"ping\n", b"pong\n") as port:
            p = self.boot_child("/sbin/netcheck", "echo", port, network="client", trace=True)
            self.assertEqual((p.returncode, p.stdout), (0, b""), p.stderr)
            self.assertIn(b"pid=2 host-pid=", p.stderr)
        with net_fixture.server(net_fixture.HTTP, net_fixture.RESPONSE) as port:
            p = self.boot_child("/sbin/internet", port, network="client")
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"internet ok\n", b""))

    def test_scaled_boot_clock_rejects_non_off_network(self):
        for divisor, network in ((2, "loopback"), (4, "client"), (64, "loopback")):
            with self.subTest(divisor=divisor, network=network):
                p = self.boot_child("/sbin/netcheck", "policy", network=network, divisor=divisor)
                self.assertEqual(p.returncode, 125, p.stderr)
                self.assertIn(b"--boot-clock-divisor", p.stderr)
        # Divisor 1 is unscaled and allowed with loopback; scaled clock is allowed when offline.
        p = self.boot_child("/sbin/netcheck", "policy", network="loopback", divisor=1)
        self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"", b""))
        p = self.boot_child("/sbin/netcheck", "off", network="off", divisor=2)
        self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"", b""))


if __name__ == "__main__":
    unittest.main(verbosity=2)
