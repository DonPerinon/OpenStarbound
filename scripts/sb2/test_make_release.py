#!/usr/bin/env python3
"""Tests for make_release.py. Run: python scripts/sb2/test_make_release.py"""
import os
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_release as mr  # noqa: E402


def touch(path, data="x"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(data)


class MakeReleaseTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def test_zip_layout_and_sbinit(self):
        client = os.path.join(self.root, "client_distribution")
        server = os.path.join(self.root, "server_distribution")
        touch(os.path.join(client, "win", "starbound.exe"))
        touch(os.path.join(client, "assets", "opensb.pak"))
        touch(os.path.join(server, "win", "starbound_server.exe"))
        path, count = mr.build("windows", client, server, self.root, "abc123", "0.1.0-sb2")
        self.assertTrue(path.endswith("sb2-engine-windows-abc123.zip"))
        with zipfile.ZipFile(path) as z:
            names = set(z.namelist())
            self.assertEqual(z.read("sb2-version.txt").decode(), "0.1.0-sb2\nabc123\n")
        self.assertIn("client/win/starbound.exe", names)
        self.assertIn("client/assets/opensb.pak", names)
        self.assertIn("client/win/sbinit.config", names)   # added from scripts/ci/windows
        self.assertIn("server/win/sbinit.config", names)
        self.assertEqual(count, 5)

    def test_game_assets_are_refused(self):
        client = os.path.join(self.root, "client_distribution")
        touch(os.path.join(client, "assets", "packed.pak"))
        with self.assertRaises(SystemExit) as e:
            mr.build("windows", client, None, self.root, "abc", "v")
        self.assertIn("packed.pak", str(e.exception))
        self.assertFalse(any(n.endswith(".zip") for n in os.listdir(self.root)))

    def test_missing_input(self):
        with self.assertRaises(SystemExit):
            mr.build("linux", os.path.join(self.root, "nope"), None, self.root, "abc", "v")

    def test_version_file(self):
        self.assertEqual(mr.read_version(), "0.1.0-sb2")


if __name__ == "__main__":
    unittest.main(verbosity=2)
