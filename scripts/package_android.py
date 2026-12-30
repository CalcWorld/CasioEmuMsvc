#!/usr/bin/env python3
"""Stage the native Android host and discovered plugin APKs, preserving signatures."""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import zipfile
from plugin_platforms import supports_platform

PRODUCT = "CasioEmuMsvc"
ABIS = {"arm64-v8a": (2, 183), "armeabi-v7a": (1, 40)}

def require(condition, message):
    if not condition:
        raise ValueError(message)

def verify_elf(data, abi, name):
    elf_class, machine = ABIS[abi]
    require(data[:6] == b"\x7fELF" + bytes([elf_class, 1]), f"Wrong ELF class: {name}")
    require(struct.unpack_from("<H", data, 18)[0] == machine, f"Wrong ELF ABI: {name}")
    if elf_class == 2:
        phoff = struct.unpack_from("<Q", data, 32)[0]
        phsize, phnum = struct.unpack_from("<HH", data, 54)
        fmt = "<IIQQQQQQ"
    else:
        phoff = struct.unpack_from("<I", data, 28)[0]
        phsize, phnum = struct.unpack_from("<HH", data, 42)
        fmt = "<IIIIIIII"
    segments = 0
    for i in range(phnum):
        values = struct.unpack_from(fmt, data, phoff + i * phsize)
        if values[0] != 1:  # PT_LOAD
            continue
        segments += 1
        offset, address = values[2:4] if elf_class == 2 else values[1:3]
        align = values[-1]
        require(align >= 16384 and (offset - address) % 16384 == 0,
                f"ELF load segment is not 16 KiB aligned: {name}")
    require(segments > 0, f"No ELF loadable segments: {name}")

def verify_apk(path, expected, tools, plugin=False, plugin_source=None, debug=False):
    subprocess.run([str(tools / "zipalign"), "-c", "-P", "16", "4", str(path)], check=True)
    subprocess.run([str(tools / "apksigner"), "verify", str(path)], check=True)
    badging = subprocess.check_output([str(tools / "aapt2"), "dump", "badging", str(path)], text=True)
    with zipfile.ZipFile(path) as apk, path.open("rb") as raw:
        names = apk.namelist()
        libs = {}
        for info in apk.infolist():
            m = re.fullmatch(r"lib/([^/]+)/([^/]+\.so)", info.filename)
            if not m:
                continue
            abi, library = m.groups()
            require(abi in ABIS, f"Unexpected production ABI: {info.filename}")
            if not plugin:
                require(not re.match(r"lib(?:SDL2|ImGui)", library, re.I),
                        f"Unexpected legacy native library in host: {library}")
            require(info.compress_type == zipfile.ZIP_STORED, f"Compressed native library: {info.filename}")
            raw.seek(info.header_offset + 26)
            name_len, extra_len = struct.unpack("<HH", raw.read(4))
            require((info.header_offset + 30 + name_len + extra_len) % 16384 == 0,
                    f"Misaligned APK native library: {info.filename}")
            verify_elf(apk.read(info), abi, info.filename)
            libs.setdefault(abi, set()).add(library)
        require(set(libs) == expected, f"Wrong ABI set in {path.name}: {set(libs)}")
        if plugin:
            meta = json.loads(apk.read("assets/plugin.json"))
            plugin_id = meta["id"]
            require(meta.get("abi") == 1 and supports_platform(meta, "android") and
                    re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]{0,39}", plugin_id), "Invalid plugin metadata")
            expected_package = "com.tele.u8emulator.plugin." + plugin_id.lower().replace("-", "_") + (".debug" if debug else "")
            require(f"package: name='{expected_package}'" in badging, f"Unexpected plugin package: {badging.splitlines()[0]}")
            require(f"versionName='{meta['version']}'" in badging, "Plugin APK version mismatch")
            major, minor, patch = (int(x) for x in meta["version"].split("."))
            require(f"versionCode='{major*1000000+minor*1000+patch+1}'" in badging, "Plugin versionCode mismatch")
            label = meta.get("name") or meta.get("locales", {}).get("en_US", {}).get("name") or plugin_id
            require(f"application-label:'{label}'" in badging or f"application: label='{label}'" in badging, "Plugin APK label mismatch")
            require(all(libset == {f"lib{plugin_id}.so"} for libset in libs.values()),
                    f"Wrong plugin binary set: {libs}")
            if plugin_source is not None:
                source = plugin_source / plugin_id
                require(json.loads((source / "plugin.json").read_text(encoding="utf-8")) == meta, "APK plugin manifest differs from source")
                if (source / "card.json").exists():
                    require(apk.read("assets/card.json") == (source / "card.json").read_bytes(), "Plugin card differs from source")
            if meta.get("card"):
                require("assets/card.json" in names, f"Missing plugin card: {plugin_id}")
            return plugin_id
        host_package="com.tele.u8emulator"+(".debug" if debug else "")
        require(f"package: name='{host_package}'" in badging, "Unexpected host package")
        require(all("libmain.so" in libset for libset in libs.values()), "Host native library missing")
        require("assets/roms.db" not in names, "ROM metadata is already embedded in libmain.so")
        require("assets/web/index.html" in names and any(n.startswith("assets/web/assets/") for n in names),
                "Host WebView frontend not packaged")
        for locale in Path("CasioEmuMsvc/locales").glob("*.lc"):
            require(apk.read("assets/locales/" + locale.name) == locale.read_bytes(), f"Missing/incorrect locale: {locale.name}")
        require(not any(n == "assets/plugin.json" or n.startswith("assets/plugins/") for n in names),
                "Host APK contains a separately distributed plugin")

def declared_plugins(source):
    return {p.parent.name.lower() for p in source.glob("*/plugin.json")
            if (p.parent / "CMakeLists.txt").is_file() and
            supports_platform(json.loads(p.read_text(encoding="utf-8")), "android")}


def package(args):
    require(re.fullmatch(r"[0-9a-f]{7,40}", args.sha), "Invalid Git short SHA")
    tools = args.sdk / "build-tools" / "35.0.1"
    args.output.mkdir(parents=True, exist_ok=True)
    require(not any(args.output.iterdir()), "Output directory must be empty")
    files = []
    for variant in ("universal", *ABIS):
        apks = list(args.host_output.glob(f"*-release-{variant}-*.apk"))
        require(len(apks) == 1, f"Expected one {variant} host APK; found {len(apks)}")
        expected = set(ABIS) if variant == "universal" else {variant}
        verify_apk(apks[0], expected, tools)
        files.append((apks[0], f"{PRODUCT}-android-{variant}-{args.sha}.apk"))
    seen = set()
    for apk in sorted(args.plugin_output.glob("**/release/*.apk")):
        plugin_id = verify_apk(apk, set(ABIS), tools, plugin=True, plugin_source=args.plugin_source)
        require(plugin_id.lower() not in seen, f"Duplicate plugin APK: {plugin_id}")
        seen.add(plugin_id.lower())
        files.append((apk, f"{PRODUCT}-Plugin-{plugin_id}-android-universal-{args.sha}.apk"))
    declared = declared_plugins(args.plugin_source)
    require(seen == declared, f"Missing or unexpected Android plugin APKs: {declared ^ seen}")
    for source, filename in files:
        shutil.copy2(source, args.output / filename)
        print(filename)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sha", required=True)
    parser.add_argument("--sdk", required=True, type=Path)
    parser.add_argument("--host-output", required=True, type=Path)
    parser.add_argument("--plugin-output", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--plugin-source", type=Path, default=Path("Plugins/modules"))
    package(parser.parse_args())
