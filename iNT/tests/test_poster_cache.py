# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline poster migration tests. All volumes and images are synthetic."""
from hashlib import sha256
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import poster_cache as pc


HEADER = b"AAPL\r\n\x1a\n".ljust(16384, b"\0")
CLEAR = bytes.fromhex("fcfdffffffffffff0000000000000000")
BLACK = CLEAR[:-2] + b"\xff\xff"


def cached(version, contents, bundle="test"):
    db = version / "scratch/SnapshotCache.cachedb"
    image = db / pc.BUNDLES / bundle / pc.COMPOSITE
    image.parent.mkdir(parents=True, exist_ok=True)
    image.write_bytes(contents)
    return db


class PosterCache(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.data = self.root / "var"
        self.providers = self.data / pc.EXTENSIONS
        self.mercury = self.providers / pc.MERCURY
        self.version = self.mercury / "configurations/id/versions/0"

    def test_cpu_compositor_uses_magic_and_preserves_earlier_backups(self):
        cache = cached(self.version, b"AAPL-1")
        gallery = cached(self.providers / pc.COLLECTIONS / "staticdescriptors/id/versions/0", b"AAPL-2")
        photo = cached(self.providers / "photo/configurations/id/versions/0", b"AAPL-3")
        png = cached(self.mercury / "descriptors/id/versions/0", b"\x89PNG")
        settings = self.version / "settings"
        settings.write_bytes(b"user")
        report = pc.refresh(self.data, "apps")
        self.assertEqual(report["policy"], "before-png")
        self.assertEqual(len(report["moved"]), 2)
        self.assertFalse(cache.exists() or gallery.exists())
        self.assertTrue(photo.exists() and png.exists())
        self.assertEqual(settings.read_bytes(), b"user")
        original = cache.with_name("SnapshotCache.before-png") / pc.BUNDLES / "test" / pc.COMPOSITE
        self.assertEqual(original.read_bytes(), b"AAPL-1")
        cached(self.version, b"AAPL-4")
        again = pc.refresh(self.data, "services")
        self.assertEqual(len(again["moved"]), 1)
        self.assertTrue(cache.with_name("SnapshotCache.before-png-2").is_dir())
        self.assertEqual(original.read_bytes(), b"AAPL-1")
        cached(self.version, b"\x89PNG")
        self.assertEqual(pc.refresh(self.data, "services")["moved"], [])
        self.assertTrue(cache.exists())

    def test_full_gpu_with_cpu_compositor_also_migrates_atx(self):
        cache = cached(self.version, b"AAPL-1")
        report = pc.refresh(self.data, "full", cpu_compositor=True)
        self.assertEqual(report["policy"], "before-png")
        self.assertFalse(cache.exists())
        self.assertTrue(cache.with_name("SnapshotCache.before-png").is_dir())

    def test_full_gpu_recovers_only_transparent_textures_once(self):
        transparent = HEADER + CLEAR * 514 + bytes(16 + 8)
        photo = self.providers / "photo/descriptors/id/versions/1"
        empty = cached(photo, b"PNG")
        cached(photo, transparent, "another")
        others = [cached(self.mercury / f"descriptors/{n}/versions/0", bits) for n, bits in enumerate([
            HEADER + BLACK, HEADER + CLEAR * 513 + BLACK, HEADER + bytes(32), HEADER + bytes(16) + CLEAR,
            b"AAPL", HEADER + CLEAR[:15], b"PNG".ljust(16384, b"\0") + CLEAR])]
        report = pc.refresh(self.data, "full")
        self.assertEqual(len(report["moved"]), 1)
        self.assertFalse(empty.exists())
        self.assertTrue(empty.with_name("SnapshotCache.empty").is_dir())
        self.assertTrue(all(db.exists() for db in others))
        cached(photo, transparent)
        self.assertEqual(pc.refresh(self.data, "full")["moved"], [])
        self.assertTrue(empty.exists())

    def test_mercury_opaque_black_exception_requires_exact_file_and_hash(self):
        # A synthetic payload with the original geometry and an intentionally different header.
        bad = (HEADER + BLACK * (293 * 633)).ljust(pc.BAD_SIZE, b"\0")
        self.assertEqual(pc.BAD_SHA256, "56e23aaaba0f51850ca2bf248bc4e2fbb08eafcc21823d3fdcacbefcad4507aa")
        cache = cached(self.version, bad)
        home = self.version / pc.BAD_HOME
        home.write_bytes(bad)
        self.assertEqual(pc.refresh(self.data, "full")["moved"], [])
        other = self.providers / pc.COLLECTIONS / "configurations/id/versions/0"
        other_db = cached(other, bad)
        other_home = other / pc.BAD_HOME
        other_home.write_bytes(bad)
        tmp = self.data / "mobile/tmp/PFTemporaryDirectory/SandboxExtendedURLRW-test" / pc.COMPOSITE
        tmp.parent.mkdir(parents=True)
        tmp.write_bytes(bad)
        different = self.mercury / "configurations/id/versions/1"
        near = bad[:-1] + b"x"
        near_db = cached(different, near)
        near_home = different / pc.BAD_HOME
        near_home.write_bytes(near)
        lock = self.version / pc.BAD_HOME.replace("-home.", "-lock.")
        lock.write_bytes(bad)
        with patch.object(pc, "BAD_SHA256", sha256(bad).hexdigest()):
            report = pc.refresh(self.data, "full")
            self.assertEqual([m["reason"] for m in report["moved"]], ["black-246", "black-246"])
            self.assertFalse(home.exists() or cache.exists())
            self.assertTrue(other_db.exists() and near_db.exists())
            self.assertEqual(near_home.read_bytes(), near)
            for path in tmp, other_home, lock:
                self.assertEqual(path.read_bytes(), bad)
            cached(self.version, bad)
            home.write_bytes(bad)
            self.assertEqual(pc.refresh(self.data, "full")["moved"], [])
            self.assertTrue(home.exists() and cache.exists())
            for change in report["moved"]:
                self.assertTrue((self.data / change["backup"]).exists())

    def test_invalid_mode_does_not_touch_data(self):
        cache = cached(self.version, b"AAPL")
        with self.assertRaises(ValueError):
            pc.refresh(self.data, "cpu")
        self.assertTrue(cache.exists())

    def test_cache_maintenance_warning_does_not_discard_source(self):
        cache = cached(self.version, b"AAPL")
        with patch.object(Path, "rename", side_effect=PermissionError("denied")):
            report = pc.refresh(self.data, "apps")
        self.assertEqual(report["warnings"], ["denied"])
        self.assertFalse(report["moved"])
        self.assertTrue(cache.exists())

    def test_hard_link_is_not_a_generated_file(self):
        outside = self.root / "external"
        outside.write_bytes(b"AAPL")
        cache = cached(self.version, b"placeholder")
        image = cache / pc.BUNDLES / "test" / pc.COMPOSITE
        image.unlink()
        image.hardlink_to(outside)
        self.assertFalse(pc.refresh(self.data, "services")["moved"])
        self.assertTrue(cache.exists())

    def test_symlinked_parent_scratch_and_image_are_ignored(self):
        external = self.root / "external"
        outside = cached(external / "id/versions/0", b"AAPL")
        db = cached(self.version, b"placeholder")
        image = db / pc.BUNDLES / "test" / pc.COMPOSITE
        image.unlink()
        try:
            image.symlink_to(outside / pc.BUNDLES / "test" / pc.COMPOSITE)
        except OSError as error:
            if os.name == "nt" and error.winerror == 1314:
                self.skipTest("Windows symlink privilege unavailable")
            raise
        (self.mercury / "descriptors").symlink_to(external, target_is_directory=True)
        other = self.version.with_name("1")
        other.mkdir()
        (other / "scratch").symlink_to(outside.parent, target_is_directory=True)
        self.assertFalse(pc.refresh(self.data, "apps")["moved"])
        self.assertTrue(outside.exists() and db.exists())


if __name__ == "__main__":
    unittest.main()
