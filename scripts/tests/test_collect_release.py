"""The Actions plugin group is a transport wrapper only, not a release asset."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
import zipfile
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from collect_release import collect

class ReleaseAssets(unittest.TestCase):
    def test_group_preserves_independent_files_and_raw_host(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/"artifacts";source.mkdir()
            expected={}
            for platform,arch,ext in (("linux","x64","zip"),("windows","x86","zip"),("android","universal","apk"),("macos","universal","zip")):
                host=f"CasioEmuMsvc-{platform}-{arch}-04ea907.{ext}"
                expected[host]=b"raw-host-"+host.encode()
                (source/host).write_bytes(expected[host])
                with zipfile.ZipFile(source/f"CasioEmuMsvc-Plugins-{platform}-{arch}-04ea907.zip","w") as group:
                    for plugin in ("ExamplePlugin","MCP","SyntheticThird"):
                        file=f"CasioEmuMsvc-Plugin-{plugin}-{platform}-{arch}-04ea907.{ext}"
                        expected[file]=b"independent-"+file.encode()
                        group.writestr("packages/"+file,expected[file])
            (source/"WebView-diagnostics-Linux-x64.zip").write_bytes(b"not released")
            collect(source,root/"release")
            self.assertEqual(expected,{p.name:p.read_bytes() for p in (root/"release").iterdir()})
    def test_duplicate_not_silently_overwritten(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/"artifacts";source.mkdir()
            file="CasioEmuMsvc-Plugin-Third-linux-x64-04ea907.zip"
            (source/file).write_bytes(b"first")
            with zipfile.ZipFile(source/"CasioEmuMsvc-Plugins-linux-x64-04ea907.zip","w") as group:
                group.writestr(file,b"second")
            with self.assertRaises(ValueError):collect(source,root/"release")
