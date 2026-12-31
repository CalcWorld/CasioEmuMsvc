"""Package layout, discovery, binary validation and failure-path tests.

Synthetic binary headers exercise structural checks; real artifacts are tested
separately by the platform build and native runtime smoke tests.
"""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import stat
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_desktop as packaging


def elf(path, machine=62, executable=False):
    header = bytearray(64)
    header[:6] = b"\x7fELF\x02\x01"
    struct.pack_into("<HH", header, 16, 2 if executable else 3, machine)
    path.write_bytes(header)
    path.chmod(0o755 if executable else 0o644)


def pe(path, machine=0x8664, dll=False):
    header = bytearray(128)
    header[:2] = b"MZ"
    struct.pack_into("<I", header, 60, 64)
    header[64:68] = b"PE\0\0"
    struct.pack_into("<H", header, 68, machine)
    struct.pack_into("<H", header, 86, 0x2000 if dll else 2)
    path.write_bytes(header)


class TestDesktopPackaging(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="desktop-package-test-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.host = self.root / "host"
        self.host.mkdir()
        self.install = self.root / "plugin-install"
        self.install.mkdir()
        self.out = self.root / "packages"
        self.manifest = self.root / "artifacts.json"
        (self.host / "locales").mkdir()
        (self.host / "locales" / "en_US.lc").write_text("synthetic locale", encoding="utf-8")
        (self.host / "roms.db").write_text("synthetic metadata", encoding="utf-8")
        for directory in ("plugins", "models", "config", "logs", "CMakeFiles"):
            (self.host / directory).mkdir()
            (self.host / directory / "fixture.txt").write_text("not a runtime artifact", encoding="utf-8")

    def plugin(self, plugin_id, platform="linux", machine=62, platforms=None):
        folder = self.install / "plugins" / plugin_id
        folder.mkdir(parents=True)
        (folder / "plugin.json").write_text(json.dumps({
            "id": plugin_id, "abi": 1, "scope": "instance", "version": "1.2.3",
            "author": "QA", "description": "synthetic", "enabled": True,
            "platforms": [platform] if platforms is None else platforms,
        }), encoding="utf-8")
        (folder / "card.json").write_text("{}", encoding="utf-8")
        (folder / "assets").mkdir()
        (folder / "assets" / "style.txt").write_text("sample", encoding="utf-8")
        if platform == "windows":
            pe(folder / (plugin_id + ".dll"), machine, dll=True)
        elif platform == "linux":
            elf(folder / (plugin_id + ".so"), machine)
        else:
            (folder / (plugin_id + ".so")).write_bytes(b"synthetic Mach-O only for mocked macOS test")
        return folder

    def args(self, platform="linux", arch="x64", **extra):
        values = dict(platform=platform, arch=arch, sha="04ea907", product_root=self.host,
                      plugin_install=self.install, output=self.out, manifest=self.manifest)
        values.update(extra)
        return argparse.Namespace(**values)

    def package(self, **kwargs):
        with contextlib.redirect_stdout(io.StringIO()):
            packaging.package(self.args(**kwargs))
        result = json.loads(self.manifest.read_text())
        self.assertEqual(set(p.name for p in self.out.iterdir()), {item["file"] for item in result})
        return {item["plugin"]: item for item in result}

    def names(self, item):
        with zipfile.ZipFile(self.out / item["file"]) as archive:
            return archive.namelist()

    @unittest.skipIf(os.name == "nt", "POSIX executable mode fixture")
    def test_linux_generic_independent_packages(self):
        elf(self.host / "CasioEmuMsvc", executable=True)
        elf(self.host / "crashpad_handler", executable=True)
        for plugin_id in ("ExamplePlugin", "MCP", "PythonPlugin", "UnexpectedThirdPlugin"):
            self.plugin(plugin_id)
        items = self.package()
        self.assertEqual(set(items), {None, "ExamplePlugin", "MCP", "PythonPlugin", "UnexpectedThirdPlugin"})
        self.assertEqual(items[None]["name"], "CasioEmuMsvc-linux-x64-04ea907")
        self.assertEqual(items[None]["file"], "CasioEmuMsvc-linux-x64-04ea907.zip")
        host = set(self.names(items[None]))
        self.assertEqual(host, {"CasioEmuMsvc", "crashpad_handler", "locales/", "locales/en_US.lc"})
        with zipfile.ZipFile(self.out / items[None]["file"]) as archive:
            self.assertTrue((archive.getinfo("CasioEmuMsvc").external_attr >> 16) & stat.S_IXUSR)
        for plugin_id in set(items) - {None}:
            item = items[plugin_id]
            self.assertEqual(item["name"], f"CasioEmuMsvc-Plugin-{plugin_id}-linux-x64-04ea907")
            prefix = f"plugins/{plugin_id}/"
            self.assertEqual(set(self.names(item)), {prefix, prefix + "plugin.json", prefix + f"{plugin_id}.so",
                             prefix + "card.json", prefix + "assets/", prefix + "assets/style.txt"})
            self.assertTrue((self.install / prefix / "plugin.json").is_file())

    @unittest.skipIf(os.name == "nt", "POSIX executable mode fixture")
    def test_platform_filter_requires_explicit_valid_manifest(self):
        elf(self.host / "CasioEmuMsvc", executable=True)
        self.plugin("Fourth", platforms=["linux", "android"])
        self.plugin("MobileOnly", platforms=["android"])
        standalone = self.plugin("StandaloneABI1", platforms=["linux"])
        manifest = standalone / "plugin.json"
        item = json.loads(manifest.read_text(encoding="utf-8"))
        result = self.package()
        self.assertEqual(set(result), {None, "Fourth", "StandaloneABI1"})
        self.assertTrue((self.install / "plugins" / "MobileOnly" / "plugin.json").exists())
        self.out = self.root / "rejected"
        del item["platforms"]
        for candidate in (item, dict(item, android=True), dict(item, platforms="linux"),
                          dict(item, platforms=["linux", 1]),
                          dict(item, platforms=["linux", "Linux"])):
            with self.subTest(candidate=candidate):
                manifest.write_text(json.dumps(candidate), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "platforms must be"):
                    self.package()
                self.assertFalse(self.out.exists())

    @unittest.skipIf(os.name == "nt", "POSIX executable mode fixture")
    def test_linux_arm64_architecture_and_wrong_target(self):
        elf(self.host / "CasioEmuMsvc", machine=183, executable=True)
        self.plugin("Third", machine=183)
        items = self.package(arch="arm64")
        self.assertIn("CasioEmuMsvc-Plugin-Third-linux-arm64-04ea907.zip", [item["file"] for item in items.values()])
        self.out = self.root / "wrong"
        with self.assertRaisesRegex(packaging.PackageError, "Wrong Linux x64 ELF"):
            self.package(arch="x64")
        self.assertFalse(self.out.exists())

    def test_windows_x86_x64_excludes_retired_plugins_from_host(self):
        for arch, machine in (("x86", 0x14C), ("x64", 0x8664)):
            with self.subTest(arch=arch):
                self.install = self.root / ("plugins-" + arch)
                self.install.mkdir()
                self.out = self.root / ("packages-" + arch)
                pe(self.host / "CasioEmuMsvc.exe", machine)
                pe(self.host / "crashpad_handler.exe", machine)
                pe(self.host / "CasioEmuHeadless.exe", machine)
                for suffix in (".lib", ".exp"):
                    (self.host / ("CasioEmuMsvc" + suffix)).write_bytes(b"stale")
                (self.host / "CasioEmuHeadless.ps1").write_text("synthetic", encoding="utf-8")
                for folder in (self.install, self.host):
                    pe(folder / "CasioEmuMsvc.Plugin.McpPlugin.dll", machine, dll=True)
                    (folder / "casioemumsvc.plugin.Custom.PDB").write_text("PDB fixture", encoding="utf-8")
                self.plugin("NewPlugin", "windows", machine)
                items = self.package(platform="windows", arch=arch)
                self.assertEqual(set(items), {None, "NewPlugin"})
                self.assertFalse(any(name.lower().startswith("casioemumsvc.plugin.")
                                     for name in self.names(items[None])))
                self.assertIn("CasioEmuHeadless.ps1", self.names(items[None]))
                self.assertNotIn("CasioEmuHeadless.exe", self.names(items[None]))
                self.assertNotIn("CasioEmuMsvc.lib", self.names(items[None]))
                self.assertNotIn("CasioEmuMsvc.exp", self.names(items[None]))
                self.assertNotIn("plugins/NewPlugin/NewPlugin.dll", self.names(items[None]))
                self.assertIn("plugins/NewPlugin/NewPlugin.dll", self.names(items["NewPlugin"]))

    def test_unsupported_ids_incomplete_plugins_and_case_collisions_fail(self):
        elf(self.host / "CasioEmuMsvc", executable=True)
        invalid_id = self.plugin("1Bad")
        with self.assertRaisesRegex(packaging.PackageError, "Invalid plugin ID"):
            self.package()
        import shutil
        shutil.rmtree(invalid_id)
        bad = self.plugin("A_bad")
        manifest = bad / "plugin.json"
        item = json.loads(manifest.read_text())
        item["id"] = "wrong"
        manifest.write_text(json.dumps(item), encoding="utf-8")
        with self.assertRaisesRegex(packaging.PackageError, "Invalid installed plugin manifest"):
            self.package()
        item["id"] = "A_bad"
        item["version"] = ""
        manifest.write_text(json.dumps(item), encoding="utf-8")
        with self.assertRaisesRegex(packaging.PackageError, "Invalid installed plugin manifest"):
            self.package()
        item["version"] = "1.0.0"
        manifest.write_text(json.dumps(item), encoding="utf-8")
        (bad / "A_bad.so").unlink()
        with self.assertRaisesRegex(packaging.PackageError, "Missing or non-local build file"):
            self.package()
        elf(bad / "A_bad.so")
        # Skip collision setup on case-insensitive filesystems (e.g. Windows).
        if not (bad.parent / "a_BAD").exists():
            collision = self.plugin("a_BAD")
            with self.assertRaisesRegex(packaging.PackageError, "Duplicate case-insensitive plugin ID"):
                self.package()
            (collision / "a_BAD.so").unlink()
        self.assertFalse(self.out.exists())

    @unittest.skipIf(os.name == "nt", "POSIX symlink and executable mode fixture")
    def test_outside_symlink_and_stale_output_are_not_published(self):
        elf(self.host / "CasioEmuMsvc", executable=True)
        folder = self.plugin("Third")
        outside = self.root / "outside.txt"
        outside.write_text("synthetic outside data", encoding="utf-8")
        link = folder / "assets" / "outside"
        try:
            link.symlink_to(outside)
        except (NotImplementedError, OSError):
            self.skipTest("File symlinks unavailable")
        with self.assertRaisesRegex(packaging.PackageError, "Missing or non-local build file"):
            self.package()
        self.assertEqual(list(self.out.iterdir()), [])
        link.unlink()
        link.symlink_to(folder / "assets" / "style.txt")
        items = self.package()
        with zipfile.ZipFile(self.out / items["Third"]["file"]) as archive:
            self.assertEqual(archive.read("plugins/Third/assets/outside"), b"sample")
        with self.assertRaisesRegex(packaging.PackageError, "output directory must be empty"):
            self.package()
        self.assertEqual(outside.read_text(), "synthetic outside data")

    @unittest.skipIf(os.name == "nt", "POSIX executable mode fixture")
    def test_mac_package_seal_boundary_and_sidecar_layout_mocked(self):
        self.host = self.root / "CasioEmuMsvc.app"
        mac = self.host / "Contents" / "MacOS"
        mac.mkdir(parents=True)
        (mac / "CasioEmuMsvc").write_bytes(b"synthetic mac app header")
        (mac / "CasioEmuMsvc").chmod(0o755)
        folder = self.plugin("Sidecar", "macos")
        library = folder / "Sidecar.so"
        original = library.read_bytes()
        calls = []

        def invoke(argv, check):
            self.assertTrue(check)
            calls.append(argv)
            if argv[0] == "ditto":
                with zipfile.ZipFile(argv[-1], "x") as archive:
                    packaging.add_tree(archive, self.host, Path(self.host.name), self.host)
            elif argv[:3] == ["codesign", "--force", "--sign"]:
                target = Path(argv[-1])
                self.assertNotEqual(target, library)
                target.write_bytes(target.read_bytes() + b" signed mock")

        with patch.object(packaging.subprocess, "check_output", return_value="x86_64 arm64\n"), \
             patch.object(packaging.subprocess, "run", side_effect=invoke):
            bundled = mac / "plugins" / "OldPlugin"
            bundled.mkdir(parents=True)
            with self.assertRaisesRegex(packaging.PackageError, "signed macOS app must not contain"):
                self.package(platform="macos", arch="universal")
            bundled.rmdir()
            bundled.parent.rmdir()
            items = self.package(platform="macos", arch="universal")
        self.assertEqual(library.read_bytes(), original)
        self.assertIn("CasioEmuMsvc.app/Contents/MacOS/CasioEmuMsvc", self.names(items[None]))
        self.assertIn("plugins/Sidecar/Sidecar.so", self.names(items["Sidecar"]))
        self.assertTrue(any(call[:4] == ["codesign", "--verify", "--deep", "--strict"] for call in calls))
        self.assertTrue(any(call[:3] == ["codesign", "--verify", "--strict"] for call in calls))
        with zipfile.ZipFile(self.out / items["Sidecar"]["file"]) as archive:
            self.assertTrue(archive.read("plugins/Sidecar/Sidecar.so").endswith(b" signed mock"))


if __name__ == "__main__":
    unittest.main()
