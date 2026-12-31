"""Every native plugin declares its supported platforms in the manifest."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from package_android import declared_plugins
from plugin_platforms import supports_platform


class TestPluginPlatforms(unittest.TestCase):
    def test_exact_platform_membership(self):
        manifest = {"id": "Fixture", "platforms": ["linux", "macos"], "android": True}
        self.assertTrue(supports_platform(manifest, "linux"))
        self.assertTrue(supports_platform(manifest, "macos"))
        self.assertFalse(supports_platform(manifest, "windows"))
        self.assertFalse(supports_platform(manifest, "android"))
        self.assertFalse(supports_platform({"platforms": []}, "android"))
        for invalid in (None, "android", True, ["android", 1], ["not-android"],
                        ["linux;android"], ["android", "Android"], ["android", "android\0"]):
            with self.subTest(invalid=invalid), self.assertRaisesRegex(ValueError, "platforms must be"):
                supports_platform({"platforms": invalid, "android": True}, "android")
        with self.assertRaisesRegex(ValueError, "platforms must be"):
            supports_platform({"android": True}, "android")

    def test_discover_only_complete_modules_supporting_android(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for plugin, platforms, complete in (
                ("ExamplePlugin", ["windows", "android"], True),
                ("MCP", ["linux", "android"], True),
                ("PythonPlugin", ["windows", "linux", "macos"], True),
                ("Fourth", ["android"], True),
                ("DesktopOnly", ["linux"], True),
                ("Unfinished", ["android"], False),
            ):
                folder = root / plugin
                folder.mkdir()
                (folder / "plugin.json").write_text(json.dumps({
                    "id": plugin, "platforms": platforms,
                }), encoding="utf-8")
                if complete:
                    (folder / "CMakeLists.txt").touch()
            self.assertEqual(declared_plugins(root), {"exampleplugin", "mcp", "fourth"})
            fourth = root / "Fourth" / "plugin.json"
            fourth.write_text('{"id":"Fourth","platforms":["linux"]}', encoding="utf-8")
            self.assertEqual(declared_plugins(root), {"exampleplugin", "mcp"})
            for invalid in ({"id":"Fourth","android":True},
                            {"id":"Fourth","platforms":["android","unknown"]}):
                fourth.write_text(json.dumps(invalid), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "platforms must be"):
                    declared_plugins(root)
