"""Generate public synthetic debugger fixtures; never use production models.

Usage: python3 CasioEmuMsvc/tests/debugger_parity_fixtures.py /tmp/debugger-models
"""
import json
from pathlib import Path
import shutil
import struct
import sys

from native_server_smoke import make_browser_model, make_models

def make_parity_models(parent):
    make_models(parent)
    make_browser_model(parent)
    browser = parent / "fixture-browser"
    romfile = browser / "test.bin"
    rom = bytearray(romfile.read_bytes())
    for address in (0x180, 0x188, 0x190):
        struct.pack_into("<H", rom, address, 0xC801)  # BNE +1.
    struct.pack_into("<HH", rom, 0x184, 0xF001, 0x0200)  # BL 0x0200.
    struct.pack_into("<6H", rom, 0x300, 0x9010, 0xD040, 0x9011, 0xD040, 0xF000, 0x300)
    romfile.write_bytes(rom)
    (browser / "labels.txt").write_text("0x184,.loop_target\n0x200,fixture_call\n0x70000,mapped_entry\n")

    short = parent / "fixture-cwii-short"
    shutil.copytree(browser,short)
    short_config=json.loads((short/"config.json").read_text())
    short_config["model_name"]="CWII short ROM fixture"
    (short/"config.json").write_text(json.dumps(short_config))
    (short/"test.bin").write_bytes(rom[:0x60000])

    counter = parent / "fixture-code-counter"
    shutil.copytree(browser,counter)
    counter_config=json.loads((counter/"config.json").read_text())
    counter_config.update(model_name="Code fetch counter",real_hardware=False)
    (counter/"config.json").write_text(json.dumps(counter_config))
    counter_rom=bytearray(0x80000)
    struct.pack_into("<HH",counter_rom,0,0x9ffe,0x100)
    # Count guest loop iterations using R0..R3, independent of the requested clock.
    struct.pack_into("<6H",counter_rom,0x100,0x1001,0x6100,0x6200,0x6300,0xf000,0x100)
    (counter/"test.bin").write_bytes(counter_rom)

    template = json.loads((parent / "fixture-cwii/config.json").read_text())
    image = (parent / "fixture-cwii/face.svg").read_bytes()
    for name, hardware, w, h in (("fixture-eps-flash", 12, 192, 64), ("fixture-t4x", 13, 96, 31)):
        folder = parent / name
        folder.mkdir()
        config = dict(template, model_name=name, hardware_id=hardware, screen_width=w,
                      screen_height=h, rom_path="test.bin", flash_path="", u16_mode=False)
        code = bytearray(0x30000 if hardware==12 else 0x20000)
        if hardware==12:
            config["flash_path"] = "flash.bin"
            struct.pack_into("<HH", code, 0x20*2, 0x0021, 0x8000)  # LJMP 0x18000.
            flash = bytearray(0x10000)
            struct.pack_into("<H", flash, 0, 0x4E5A)
            (folder / "flash.bin").write_bytes(flash)
            (folder / "labels.txt").write_text("0x18000,flash_entry\n")
        else:
            config["status"] = [{"sprite":"fixture_status","byte":0,"bit":0}]
            config["sprites"] = dict(config["sprites"],fixture_status=config["sprites"]["rsd_pixel"])
            struct.pack_into("<H", code, 0x100*2, 0x9101)  # CALL 0x0101.
        (folder / "test.bin").write_bytes(code)
        (folder / "face.svg").write_bytes(image)
        (folder / "config.json").write_text(json.dumps(config))

if __name__ == "__main__":
    make_parity_models(Path(sys.argv[1]))
