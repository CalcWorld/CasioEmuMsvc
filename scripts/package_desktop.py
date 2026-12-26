#!/usr/bin/env python3
"""Package a completed native desktop build and its independently installed plugins.

Run after CMake --install Plugins into a separate staging prefix. Each optional
server plugin is a ZIP rooted at plugins/<id>; the host ZIP excludes these.
On macOS extract plugin ZIPs beside CasioEmuMsvc.app, not inside its signed bundle.
No Python dependencies. The build/install trees are never changed.
"""

import argparse
from dataclasses import asdict, dataclass
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import zipfile

ARCHES = {"windows": ("x86", "x64"), "linux": ("x64", "arm64"), "macos": ("universal",)}
IDENTIFIER = re.compile(r"[A-Za-z][A-Za-z0-9_-]{0,39}\Z", re.ASCII)
LEGACY_WINDOWS = ("CasioEmuMsvc.Plugin.McpPlugin.dll", "CasioEmuMsvc.Plugin.McpPlugin.pdb")
WINDOWS_RUNTIME_SUFFIXES = {".exe", ".dll", ".pdb", ".lib", ".exp", ".manifest"}
PRODUCT = "CasioEmuMsvc"


class PackageError(RuntimeError):
    pass


@dataclass(frozen=True)
class Artifact:
    name: str
    file: str
    platform: str
    arch: str
    plugin: str | None = None


def check(condition, message):
    if not condition:
        raise PackageError(message)


def below(path, root):
    return path.resolve().is_relative_to(root.resolve())


def regular(path, root):
    check(path.is_file() and below(path, root), f"Missing or non-local build file: {path}")
    return path.resolve()


def architecture(path, platform, arch, plugin=False):
    """Reject accidentally packaged wrong-architecture build outputs."""
    with path.open("rb") as stream:
        header = stream.read(64)
        if platform == "windows":
            check(len(header) >= 64 and header[:2] == b"MZ", f"Not a PE binary: {path}")
            stream.seek(struct.unpack_from("<I", header, 60)[0])
            pe = stream.read(24)
            expected = {"x86": 0x14C, "x64": 0x8664}[arch]
            check(len(pe) >= 24 and pe[:4] == b"PE\0\0" and
                  struct.unpack_from("<H", pe, 4)[0] == expected,
                  f"Wrong Windows {arch} binary: {path}")
            if plugin:
                check(struct.unpack_from("<H", pe, 22)[0] & 0x2000, f"Not a PE DLL: {path}")
        elif platform == "linux":
            machine = {"x64": 62, "arm64": 183}[arch]
            check(len(header) >= 20 and header[:4] == b"\x7fELF" and header[4:6] == b"\x02\x01" and
                  struct.unpack_from("<H", header, 18)[0] == machine,
                  f"Wrong Linux {arch} ELF: {path}")
            kind = struct.unpack_from("<H", header, 16)[0]
            check(kind == 3 if plugin else kind in (2, 3), f"Unexpected ELF type: {path}")
        else:
            found = subprocess.check_output(["lipo", "-archs", str(path)], text=True).split()
            check(set(found) == {"x86_64", "arm64"}, f"Wrong macOS universal binary: {path} ({found})")


def add_tree(archive, path, name, root):
    """ZIP complete installed directories, including additional plugin resources.

    Internal regular-file symlinks are stored as regular copies so the ZIP works
    with ordinary extractors on all three platforms. Never follow an outside
    symlink or archive special files. The macOS app uses native ditto instead.
    """
    if path.is_symlink():
        actual = regular(path, root)
        archive.write(actual, str(name))
    elif path.is_file():
        archive.write(regular(path, root), str(name))
    elif path.is_dir():
        check(below(path, root), f"Directory outside build stage: {path}")
        archive.write(path, str(name))
        for child in sorted(path.iterdir(), key=lambda item: item.name):
            add_tree(archive, child, name / child.name, root)
    else:
        raise PackageError(f"Not an installed file or directory: {path}")


def copy_tree(path, destination, root):
    """Copy an installed tree for macOS signing, preserving source file modes."""
    if path.is_symlink() or path.is_file():
        shutil.copy2(regular(path, root), destination)
    elif path.is_dir():
        check(below(path, root), f"Directory outside build stage: {path}")
        destination.mkdir()
        for child in sorted(path.iterdir(), key=lambda item: item.name):
            copy_tree(child, destination / child.name, root)
        shutil.copystat(path, destination)
    else:
        raise PackageError(f"Not an installed file or directory: {path}")


def plugins(install, platform, arch):
    """Use CMake's installed plugin manifests, never a hardcoded plugin list."""
    root = install / "plugins"
    check(not root.is_symlink(), f"Invalid plugin install directory: {root}")
    if not root.exists():
        return []
    check(root.is_dir(), f"Invalid plugin install directory: {root}")
    result = []
    seen = set()
    suffix = ".dll" if platform == "windows" else ".so"
    for directory in sorted(root.iterdir(), key=lambda item: item.name):
        check(directory.is_dir() and not directory.is_symlink(), f"Invalid installed plugin directory: {directory}")
        plugin_id = directory.name
        check(IDENTIFIER.fullmatch(plugin_id), f"Invalid plugin ID: {plugin_id}")
        check(plugin_id.casefold() not in seen, f"Duplicate case-insensitive plugin ID: {plugin_id}")
        seen.add(plugin_id.casefold())
        manifest = regular(directory / "plugin.json", directory)
        with manifest.open(encoding="utf-8") as handle:
            item = json.load(handle)
        check(isinstance(item, dict) and item.get("id") == plugin_id and type(item.get("abi")) is int and
              item["abi"] == 1 and item.get("scope") in ("instance", "service") and
              isinstance(item.get("version"), str) and bool(item["version"].strip()) and
              isinstance(item.get("author"), str) and isinstance(item.get("description"), str) and
              isinstance(item.get("enabled"), bool), f"Invalid installed plugin manifest: {manifest}")
        library = regular(directory / (plugin_id + suffix), directory)
        architecture(library, platform, arch, plugin=True)
        result.append((plugin_id, directory))
    return result


def zip_plugin(destination, directory, plugin_id, platform, arch):
    source = directory
    with tempfile.TemporaryDirectory(prefix="plugin-package-", dir=destination.parent) as tmp:
        # Ad-hoc sign the distributable Mach-O itself, without modifying the
        # original install tree (or requiring users to change a signed app).
        if platform == "macos":
            source = Path(tmp) / directory.name
            copy_tree(directory, source, directory)
            for binary in sorted(source.rglob("*")):
                if binary.is_file() and binary.suffix in (".so", ".dylib"):
                    architecture(binary, platform, arch, plugin=True)
                    subprocess.run(["codesign", "--force", "--sign", "-", str(binary)], check=True)
                    subprocess.run(["codesign", "--verify", "--strict", str(binary)], check=True)
        with zipfile.ZipFile(destination, "x", zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
            add_tree(archive, source, PurePosixPath("plugins") / plugin_id, source)


def zip_host(destination, product, install, platform, arch):
    if platform == "macos":
        check(product.name == PRODUCT + ".app", f"Expected {PRODUCT}.app: {product}")
        executable = regular(product / "Contents" / "MacOS" / PRODUCT, product)
        check(executable.stat().st_mode & stat.S_IXUSR, f"Host executable is not executable: {executable}")
        architecture(executable, platform, arch)
        bundled = product / "Contents" / "MacOS" / "plugins"
        check(not bundled.exists() or not any(bundled.iterdir()),
              "The signed macOS app must not contain separately distributed plugins; install them into a separate prefix")
        subprocess.run(["codesign", "--verify", "--deep", "--strict", str(product)], check=True)
        subprocess.run(["ditto", "-c", "-k", "--sequesterRsrc", "--keepParent", str(product), str(destination)], check=True)
        return
    executable_name = PRODUCT + (".exe" if platform == "windows" else "")
    executable = regular(product / executable_name, product)
    if platform == "linux":
        check(executable.stat().st_mode & stat.S_IXUSR, f"Host executable is not executable: {executable}")
    architecture(executable, platform, arch)
    files = {executable_name: executable}
    if platform == "windows":
        # Preserve the established Windows Release runtime/PDB files and root
        # legacy ImGui MCP DLL. Exclude CMake build dirs, optional plugin dirs,
        # user models, config and diagnostics, just as a clean installation should.
        for path in sorted(product.iterdir(), key=lambda item: item.name):
            if path.name.lower() in {"casioemuheadless.exe", "casioemuheadless.pdb"}:
                continue  # Left over from older incremental builds.
            if path.is_file() and (path.suffix.lower() in WINDOWS_RUNTIME_SUFFIXES or path.name == "CasioEmuHeadless.ps1"):
                files[path.name] = regular(path, product)
        for name in LEGACY_WINDOWS:
            path = install / name
            if path.exists():
                item = regular(path, install)
                if name in files and files[name] != item:
                    raise PackageError(f"Legacy Windows plugin exists in both staging roots: {name}")
                if item.suffix.lower() == ".dll":
                    architecture(item, platform, arch, plugin=True)
                files[name] = item
    else:
        crashpad = product / "crashpad_handler"
        if crashpad.exists():
            files[crashpad.name] = regular(crashpad, product)
            architecture(files[crashpad.name], platform, arch)
    # The actual desktop CMake post-build stages locales and roms.db here.
    for name in ("locales", "roms.db"):
        path = product / name
        if path.exists():
            files[name] = path
    with zipfile.ZipFile(destination, "x", zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for name, path in sorted(files.items()):
            root = install if path.parent == install and name in LEGACY_WINDOWS else product
            add_tree(archive, path, PurePosixPath(name), root)


def package(args):
    platform, arch, sha = args.platform, args.arch, args.sha.lower()
    check(arch in ARCHES[platform], f"Unsupported {platform} architecture: {arch}")
    check(re.fullmatch(r"[0-9a-f]{7,40}", sha, re.ASCII), "Expected a Git short SHA (7–40 hexadecimal digits)")
    product, install, output = Path(args.product_root).resolve(), Path(args.plugin_install).resolve(), Path(args.output).resolve()
    check(product.is_dir(), f"Missing native product directory: {product}")
    check(install.is_dir(), f"Missing CMake plugin install prefix: {install}")
    check(not below(output, product) and not below(output, install), "Select an output directory outside both staging roots")
    check(not output.exists() or (output.is_dir() and not any(output.iterdir())), f"Package output directory must be empty: {output}")
    if args.manifest:
        manifest = Path(args.manifest).resolve()
        check(not below(manifest, product) and not below(manifest, install), "Select a manifest path outside both staging roots")
    discovered = plugins(install, platform, arch)
    names = [(None, f"{PRODUCT}-{platform}-{arch}-{sha}")] + [(plugin_id, f"{PRODUCT}-Plugin-{plugin_id}-{platform}-{arch}-{sha}") for plugin_id, _ in discovered]
    artifacts = [Artifact(name, name + ".zip", platform, arch, plugin_id) for plugin_id,name in names]
    output.mkdir(parents=True, exist_ok=True)
    # Build all files in a temporary sibling; no partial collection is left for
    # CI to publish if one package fails. Source stages remain untouched.
    with tempfile.TemporaryDirectory(prefix="desktop-packages-", dir=output.parent) as tmp:
        temp = Path(tmp)
        zip_host(temp / artifacts[0].file, product, install, platform, arch)
        for artifact, (plugin_id, directory) in zip(artifacts[1:], discovered):
            zip_plugin(temp / artifact.file, directory, plugin_id, platform, arch)
        for artifact in artifacts:
            with zipfile.ZipFile(temp / artifact.file) as archive:
                check(archive.testzip() is None, f"Invalid package: {artifact.file}")
        for artifact in artifacts:
            shutil.move(temp / artifact.file, output / artifact.file)
    result = json.dumps([asdict(item) for item in artifacts], ensure_ascii=False, indent=2) + "\n"
    if args.manifest:
        manifest = Path(args.manifest)
        manifest.parent.mkdir(parents=True, exist_ok=True)
        manifest.write_text(result, encoding="utf-8")
    print(result, end="")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", required=True, choices=ARCHES)
    parser.add_argument("--arch", required=True)
    parser.add_argument("--sha", required=True)
    parser.add_argument("--product-root", required=True, help="Directory containing the executable, or macOS .app")
    parser.add_argument("--plugin-install", required=True, help="Completed CMake --install Plugins prefix")
    parser.add_argument("--output", required=True, help="An empty directory outside the build/install stages")
    parser.add_argument("--manifest", help="Optional JSON file listing each artifact stem and filename")
    try:
        package(parser.parse_args())
    except (PackageError, OSError, ValueError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Desktop packaging failed: {error}\n")


if __name__ == "__main__":
    main()
