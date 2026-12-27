import unittest

from phase5a_services import location, programs


class ServicePaths(unittest.TestCase):
    def test_program_sources(self):
        db = {"LaunchDaemons": {"a": {"Program": "/bin/a", "ProgramArguments": ["a"]},
                                "b": {"ProgramArguments": ["/bin/b", "-f"]}},
              "AppExtensions": {"c": {"_executablePath": "/bin/c"}},
              "AppRemovalServices": {"d": {"_executablePath": "/bin/d"}}}
        self.assertEqual(list(programs(db)), [(x, "/bin/" + x) for x in "abcd"])

    def test_volumes(self):
        self.assertEqual(location("/usr/libexec/x"), ("OS", "", "usr/libexec/x"))
        for name, volume in (("App", "AppOS"), ("OS", "SystemOS")):
            prefix = "System/Cryptexes/" + name
            self.assertEqual(location(f"/{prefix}/usr/libexec/x"),
                             ("Cryptex1," + volume, prefix, "usr/libexec/x"))

    def test_invalid_paths(self):
        for path in (None, "", "bin/foo", "//share", "/../a", "/a/./b",
                     "/a\\b", "/C:/a", "/a\0b", "/a//b"):
            with self.subTest(path=path), self.assertRaises(ValueError):
                location(path)


if __name__ == "__main__":
    unittest.main()
