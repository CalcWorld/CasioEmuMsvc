#!/usr/bin/env python3
"""Publish raw host artifacts and each standalone plugin from Actions' groups."""
from pathlib import Path
import re
import shutil
import sys
import zipfile

HOST = re.compile(r"CasioEmuMsvc-(?:windows|linux|macos|android|web)-[A-Za-z0-9_-]+-[a-f0-9]{7,40}\.(?:zip|apk)")
PLUGIN = re.compile(r"CasioEmuMsvc-Plugin-[A-Za-z0-9_-]+-(?:windows|linux|macos|android)-[A-Za-z0-9_-]+-[a-f0-9]{7,40}\.(?:zip|apk)")
GROUP = re.compile(r"CasioEmuMsvc-Plugins-[A-Za-z0-9_-]+-[a-f0-9]{7,40}\.zip")

def collect(source, destination):
    destination.mkdir(parents=True, exist_ok=True)
    def target(name):
        path = destination / name
        if path.exists():
            raise ValueError(f"Duplicate release asset: {name}")
        return path
    for artifact in sorted(source.iterdir()):
        name = artifact.name
        if not artifact.is_file():
            continue
        if HOST.fullmatch(name) or PLUGIN.fullmatch(name):
            shutil.copy2(artifact, target(name))
        elif GROUP.fullmatch(name):
            with zipfile.ZipFile(artifact) as group:
                for item in group.infolist():
                    if item.is_dir():
                        continue
                    filename = Path(item.filename).name
                    if not PLUGIN.fullmatch(filename):
                        raise ValueError(f"Unexpected plugin group member: {filename}")
                    with group.open(item) as inp, target(filename).open("xb") as out:
                        shutil.copyfileobj(inp, out)
    if not any(destination.iterdir()):
        raise ValueError("No release files")
    for file in sorted(destination.iterdir()):
        print(file.name)

if __name__ == "__main__":
    collect(Path(sys.argv[1]), Path(sys.argv[2]))
