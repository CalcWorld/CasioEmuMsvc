"""Exercise the real native server against generated models, never user ROMs.

Usage: python3 CasioEmuMsvc/tests/native_server_smoke.py /path/to/CasioEmuMsvc
Requires Node.js with WebSocket support and the installed frontend dependencies.
"""
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import signal
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import urllib.request
import urllib.error
import urllib.parse

REPO = Path(__file__).resolve().parents[2]


def make_models(parent):
    rect = lambda x, y, w, h: dict(x=x, y=y, w=w, h=h)
    sprite = lambda area: dict(src=area, dest=area)
    for name, hw in (("fixture-cwii", 5), ("fixture-svg", 5), ("fixture-5800p", 6), ("fixture-eps6009", 10)):
        folder = parent / name
        folder.mkdir(parents=True)
        config = dict(model_name=name, hardware_id=hw, csr_mask=15,
                      real_hardware=True, pd_value=0, interface_path="face.svg",
                      rom_path="zero.bin", flash_path="", ink_color=dict(r=0,g=0,b=0),
                      enable_new_screen=True, is_sample_rom=False, legacy_ko=False,
                      u16_mode=hw == 5, large_model=hw == 5, ml620_mirroring=False,
                      screen_width=192 if hw == 5 else 96,
                      screen_height=64 if hw == 5 else 32, screen_scale_y=1.0,
                      buttons=[dict(rect=rect(4, 76, 20, 16), kiko=0x11, keyname="1")],
                      sprites=dict(rsd_interface=sprite(rect(0, 0, 200, 100)),
                                   rsd_pixel=sprite(rect(4, 4, 1, 1))))
        pieces = ['<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100" viewBox="0 0 200 100">',
                  '<rect width="200" height="100" fill="#283343"/>',
                  '<rect id="screenSlot" x="4" y="4" width="192" height="64" fill="#cedac7"/>',
                  '<rect data-ki="2" data-ko="2" x="4" y="76" width="20" height="16" fill="#eee"/>']
        if name == "fixture-svg":
            config["board_path"] = "face.svg"
            config["sprites"].pop("rsd_pixel")
            config["sprites"]["rsd_s"] = {"index": 0}
            config.pop("buttons")
            pieces.append('<svg id="status" x="4" y="4" width="192" height="4"><rect x="2" y="0" width="6" height="3" fill="#333"/></svg>')
        if hw == 10:
            config.update(screen_width=247, screen_height=93)
        if hw == 6:
            config["flash_path"] = "flash.dmp"
            (folder / "flash.dmp").write_bytes(bytes([255]) * 0x80000)
        (folder / "config.json").write_text(json.dumps(config))
        (folder / "face.svg").write_text("".join(pieces) + "</svg>")
        (folder / "zero.bin").write_bytes(bytes(0x30000 if hw == 10 else 0x80000))


def make_browser_model(parent):
    """Generated nX smoke program: mirror one matrix contact onto one LCD dot."""
    folder = parent / "fixture-browser"
    folder.mkdir()
    source = parent / "fixture-cwii"
    cfg = json.loads((source / "config.json").read_text())
    cfg.update(model_name="Browser fixture", rom_path="test.bin")
    (folder / "config.json").write_text(json.dumps(cfg))
    face = (source / "face.svg").read_text()
    (folder / "face.svg").write_text(face)
    (folder / "updated.svg").write_text(face.replace("#283343", "#1448ac"))

    rom = bytearray(0x80000)
    struct.pack_into("<HH", rom, 0, 0x9FFE, 0x0100)  # Initial SP and PC.
    boot = (
        0x0001, 0x9011, 0xF03D,  # Power the LCD.
        0x0015, 0x9011, 0xF031,  # Dot/status rendering without vertical flip.
        0x001F, 0x9011, 0xF032,  # Contrast.
        0x0002, 0x9011, 0xF046,  # Drive KO1.
        0x01FF,                  # No previously sampled value.
    )
    loop = 0x100 + 2 * len(boot)
    sample = (
        0x9010, 0xF040, 0x2002, 0x4002,  # Read KI, isolate and invert KI1.
        0x8017, 0xC9FA,                  # Compare previous value; repeat if unchanged.
        0x8100, 0x9011, 0xF820,          # Save the sample; write bit 1 of dot row 1.
        0xF000, loop,                    # Repeat.
    )
    struct.pack_into(f"<{len(boot + sample)}H", rom, 0x100, *(boot + sample))
    (folder / cfg["rom_path"]).write_bytes(rom)


def shared_import_lcd_rules(base, parent):
    headers = {"Origin": "https://emu.example", "X-Forwarded-Proto": "https",
               "Content-Type": "application/octet-stream"}

    def call(path, body=None, method=None):
        req = urllib.request.Request(base + path, data=body, method=method, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=5) as response:
                return response.status, response.read()
        except urllib.error.HTTPError as exc:
            return exc.code, exc.read()

    endpoint = "/api/local/import-files"
    source = parent / "fixture-svg"
    # The raw transfer includes the original board and binary cache, if present.
    valid = [(name, (source / name).read_bytes()) for name in ("config.json", "face.svg", "zero.bin")]
    def send(files, *, extra=b"", folder="shared-import", entries=None):
        manifest = {"folder": folder, "files": entries if entries is not None else
                    [[name, len(data)] for name, data in files]}
        body = json.dumps(manifest).encode() + b"\n" + b"".join(data for _, data in files) + extra
        return call(endpoint, body)

    before = {p.name for p in parent.iterdir()}
    for entries in [
        valid + [("face.svg", b"duplicate")],
        valid + [(f"extra{i}", b"") for i in range(126)],
        valid + [("a/b", b"x"), ("a//b", b"y")],
        valid + [("../outside.bin", b"bad")],
        valid + [("bad:name", b"bad")],
        valid + [("bad\\name", b"bad")],
    ]:
        assert send(entries)[0] == 400, [name for name, _ in entries][-3:]
    assert send(valid, entries=[[name,len(data)] for name,data in valid]+[["bad", -1]])[0] == 400
    assert send(valid, entries=[[name,len(data)] for name,data in valid]+[["bad", 0.5]])[0] == 400
    assert send(valid, extra=b"trailing")[0] == 400
    assert send(valid[:-1])[0] == 400, "missing ROM"
    assert send(valid+[("config.bin",b"bad binary")])[0] == 400
    assert send(valid, folder="x"*65536)[0] == 400, "oversized manifest"
    assert send(valid, entries=[["huge",256*1024*1024]])[0] == 400
    assert {p.name for p in parent.iterdir()} == before, "rejected import was published"

    # Exactly 128 files, nested assets and a valid board geometry still work.
    accepted = valid + [(f"extras/{i}", bytes([i])) for i in range(125)]
    for dest in ("shared-import", "shared-import-2"):
        assert send(accepted)[0] == 201
        for name, body in accepted:
            assert (parent / dest / name).read_bytes() == body
        assert (parent / dest / "config.bin").is_file()
    entries = json.loads(call("/api/local/models")[1])["models"]
    for row in [r for r in entries if r["folder"].startswith("shared-import")]:
        assert call("/api/local/models/"+row["id"],method="DELETE")[0] == 204
    assert {p.name for p in parent.iterdir()} == before
    print("PASS shared raw import bounds, duplicates, paths, bin/JSON resources, nested assets and collision rollback")

    endpoint = "/api/settings/lcd"
    original = json.loads(call(endpoint)[1])
    rates = json.loads(call(endpoint+"/rates")[1])
    assert rates == [15,30,60,90,120,144]
    def put(body):
        return call(endpoint,body,method="PUT")[0]
    try:
        for fps in rates:
            settings = {"ghosting":False,"fps":fps}
            assert put(json.dumps(settings).encode()) == 204
            assert json.loads(call(endpoint)[1]) == settings
        current = json.loads(call(endpoint)[1])
        for body in (b'{"ghosting":false,"fps":0}',b'{"ghosting":false,"fps":17}',
                     b'{"ghosting":false,"fps":60.0}',b'{"ghosting":1,"fps":60}',
                     b'{"ghosting":false,"fps":60,"extra":0}',b'{',b'null'):
            assert put(body) == 400, body
            assert json.loads(call(endpoint)[1]) == current
        assert put(b' '*256+b'{}') == 413
        assert json.loads(call(endpoint)[1]) == current
    finally:
        assert put(json.dumps(original).encode()) == 204
    print("PASS authoritative LCD rates, validation and unchanged persisted state")


def model_clone_smoke(base, parent):
    def call(path, options=None, method="GET"):
        req = urllib.request.Request(base + "/api/local/" + path,
            data=json.dumps(options).encode() if options else None, method=method,
            headers={"Origin": base, "Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=6) as response:
                return response.status, json.load(response) if response.status != 204 else None
        except urllib.error.HTTPError as exc:
            return exc.code, None

    index = {m["folder"]: m["id"] for m in call("models")[1]["models"]}
    def clone(source, folder, saves=False, name="Cloned"):
        return call("clone/" + index[source], {"folder": folder, "name": name, "saves": saves}, "POST")

    before = set(parent.iterdir())
    for invalid in ["../escape", "bad/name", "bad\\name", ".hidden", "fixture-cwii", "NUL"]:
        assert clone("fixture-cwii", invalid)[0] in (400, 409), invalid
    assert set(parent.iterdir()) == before
    status, result = clone("fixture-5800p", "clone-flash")
    assert status == 200, status
    assert (parent/"clone-flash"/"flash.dmp").read_bytes() == (parent/"fixture-5800p"/"flash.dmp").read_bytes()
    assert call("models/" + result["id"], method="DELETE")[0] == 204

    status, result = clone("fixture-cwii", "source-copy")
    assert status == 200
    index["source-copy"] = result["id"]
    source = parent / "source-copy"
    (source / "extras").mkdir()
    (source / "extras" / "labels.txt").write_bytes(b"extra")
    (source/".casioemu-snapshot-123").mkdir()
    (source/".casioemu-snapshot-123"/"pending").write_bytes(b"temporary")
    sessions = ["ram.dmp", "pram.dmp", "flash.dmp", "snapshots.snapshot"]
    for item in sessions + ["config.bin.bak", "test.tmp"]:
        (source/item).write_bytes(b"state")
    try:
        (source/"external").symlink_to(parent/"fixture-cwii", target_is_directory=True)
    except OSError:
        pass
    for saves in (False, True):
        if saves:
            (source/"config.json").unlink()
        status, result = clone("source-copy", "model 副本", saves, "New name")
        assert status == 200, status
        dest = parent/"model 副本"
        assert (dest/"extras"/"labels.txt").read_bytes() == b"extra"
        assert not (dest/"external").exists()
        assert not (dest/".casioemu-snapshot-123").exists()
        assert not (dest/"test.tmp").exists() and not (dest/"config.bin.bak").exists()
        assert (dest/"config.json").exists() != saves
        assert call("editor/" + result["id"])[1]["general"]["name"] == "New name"
        if not saves:
            assert json.loads((dest/"config.json").read_text(encoding="utf8"))["model_name"] == "New name"
        for item in sessions:
            assert (dest/item).exists() == saves
        assert call("models/" + result["id"], method="DELETE")[0] == 204
    (source/"config.bin").write_bytes(b"corrupt")
    assert clone("source-copy", "failed")[0] >= 400
    assert set(parent.iterdir()) == before | {source}
    assert call("models/" + index["source-copy"], method="DELETE")[0] == 204
    assert set(parent.iterdir()) == before
    print("PASS native folder clone, required flash, independent saves, binary-only, path and collision checks")


def model_editor_smoke(base, parent):
    headers = {"Origin": "https://emu.example", "X-Forwarded-Proto": "https", "Content-Type": "application/json"}

    def call(route, body=None):
        req = urllib.request.Request(base + route,
                                     data=json.dumps(body).encode() if body is not None else None,
                                     method="PUT" if body is not None else "GET", headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=3) as response:
                return response.status, json.load(response)
        except urllib.error.HTTPError as exc:
            return exc.code, json.load(exc)

    _, catalog = call("/api/local/models")
    index = {m["folder"]: m["id"] for m in catalog["models"]}
    routes = {key: "/api/local/editor/" + value for key, value in index.items()}
    route = routes["fixture-cwii"]
    cfg = parent / "fixture-cwii" / "config.json"
    data = json.loads(cfg.read_text())
    data["editor_roundtrip"] = {"unrecognized": "preserved"}
    cfg.write_text(json.dumps(data))
    code, original = call(route)
    assert code == 200
    known = ["cycles_per_second","timer1_source_hz","timer_cycle_divisor","ice_timer_scheduling",
             "limit_spd","is_unpacked_nibbles","ti_dram_banks","port_b_input_mask","port_b_input_value",
             "port_c_input_mask","port_c_input_value"]
    assert original["knownExtraKeys"] == known
    _, draft = call(route)
    draft["general"]["name"] += " saved"
    draft["keys"][0]["keyname"] = "F8"
    draft["keys"][0]["rect"][0] += 2
    code, saved = call(route, draft)
    assert code == 200, saved
    assert saved["keys"][0]["keyname"] == "F8" and saved["keys"][0]["rect"][0] == 6
    assert json.loads(cfg.read_text())["editor_roundtrip"] == data["editor_roundtrip"]
    assert (cfg.parent / "config.json.bak").is_file()
    assert (cfg.parent / "config.bin.bak").is_file()
    assert call(route, original)[0] == 409
    before_extra = cfg.read_bytes(), (cfg.parent / "config.bin").read_bytes()
    for invalid in [[["custom", "one"], ["custom", "two"]], [["", "x"]], [[" \t", "x"]]]:
        code, problem = call(route, dict(saved, extra=invalid))
        assert code == 422 and problem["error"] == "extra" and problem["field"] == "extra"
        assert (cfg.read_bytes(), (cfg.parent / "config.bin").read_bytes()) == before_extra
    draft = dict(saved)
    draft["extra"] = [["custom", "one"]]
    code, saved = call(route, draft)
    assert code == 200 and saved["extra"] == draft["extra"] and saved["knownExtraKeys"] == known
    assert json.loads(cfg.read_bytes())["extra"] == {"custom": "one"}
    saved["extra"] = []
    assert call(route, saved)[0] == 200
    assert "extra" not in json.loads(cfg.read_bytes())
    cache = cfg.with_name("config.bin")
    previous = cache.read_bytes()
    data = json.loads(cfg.read_bytes())
    data["model_name"] += " from JSON"
    cfg.write_text(json.dumps(data))
    os.utime(cfg, (time.time()+60, time.time()+60))
    assert call(route)[1]["general"]["name"] != data["model_name"]
    source = cfg.read_bytes()
    cfg.write_bytes(b"{")
    assert call(route)[0] == 200
    assert call(route, {"reloadJson": True})[0] == 422
    assert cache.read_bytes() == previous
    cfg.write_bytes(source)
    code, loaded = call(route, {"reloadJson": True})
    assert code == 200 and loaded["general"]["name"] == data["model_name"] and loaded["knownExtraKeys"] == known
    assert cfg.read_bytes() == source and cache.read_bytes() != previous
    assert call(route)[1]["general"]["name"] == data["model_name"]
    good_config = cfg.read_bytes()

    # Fault the second replacement while leaving the original source valid.
    # The attempted edit must not alter the source or become active.
    cache, hold = cfg.parent / "config.bin", cfg.parent / "config.test-hold"
    cache.rename(hold)
    cache.mkdir()
    try:
        code, draft = call(route)
        assert code == 200
        draft["general"]["name"] += " must not be written"
        assert call(route, draft)[0] == 422
        assert cfg.read_bytes() == good_config
    finally:
        cache.rmdir()
        hold.rename(cache)

    board_route = routes["fixture-svg"]
    _, board = call(board_route)
    assert board["board"] and board["boardSource"]
    board["keys"][0]["kiko"] += 1
    assert call(board_route, board)[0] == 422
    _, board = call(board_route)
    board["keys"][0]["keyname"] = "F9"
    face = parent / "fixture-svg" / "face.svg"
    source = face.read_bytes()
    assert call(board_route, board)[0] == 200
    assert face.read_bytes() == source

    # The board file's contents/size are identical. Only its subsecond
    # modification time changes, while the editor is open.
    base_ns = (face.stat().st_mtime_ns // 10**9) * 10**9
    atime_ns = face.stat().st_atime_ns
    os.utime(face, ns=(atime_ns, base_ns + 100_000))
    original_stamp = face.stat().st_mtime_ns
    _, before_tick = call(board_route)
    os.utime(face, ns=(atime_ns, base_ns + 200_000))
    if face.stat().st_mtime_ns != original_stamp:
        assert face.stat().st_mtime_ns // 10**9 == original_stamp // 10**9
        before_tick["general"]["name"] += " stale"
        assert call(board_route, before_tick)[0] == 409
        assert face.read_bytes() == source
        print("PASS subsecond board timestamp invalidates old editor revision")
    _, result = call(board_route)
    assert result["keys"][0]["keyname"] == "F9"
    alternate = face.with_name("alternate.svg")
    alternate.write_bytes(source.replace(b'x="4" y="76"', b'x="12" y="76"'))
    result["general"]["boardPath"] = "absent.svg"
    assert call(board_route, result)[0] == 422
    result["general"]["boardPath"] = alternate.name
    code, updated = call(board_route, result)
    assert code == 200 and updated["boardPath"] == alternate.name
    assert updated["keys"][0]["rect"] != result["keys"][0]["rect"]
    updated["general"]["boardPath"] = face.name
    assert call(board_route, updated)[0] == 200
    _, instances = call("/api/instances")
    assert not instances["instances"], "Editing a model must not start an instance"
    print("PASS model editor: native reload, stale revision, rollback, SVG keys and source preservation")


def model_asset_path_smoke(base, parent):
    headers = {"Origin": "https://emu.example", "X-Forwarded-Proto": "https"}
    def request(route, method="GET", body=None, extra=None):
        req = urllib.request.Request(base + route, method=method, data=body,
                                     headers={**headers, **(extra or {})})
        try:
            with urllib.request.urlopen(req, timeout=10) as response:
                return response.status, response.read()
        except urllib.error.HTTPError as exc:
            return exc.code, exc.read()

    _, value = request("/api/local/models")
    entry = next(m for m in json.loads(value)["models"] if m["folder"] == "fixture-cwii")
    route = "/api/local/editor/" + entry["id"]
    export = "/api/local/export/" + entry["id"]

    def change_path(name):
        _, payload = request(route)
        current = json.loads(payload)
        current["general"]["interfacePath"] = str(name)
        status, output = request(route, "PUT", json.dumps(current).encode(), {"Content-Type": "application/json"})
        assert status == 200, output
        assert json.loads(output)["general"]["interfacePath"] == str(name)

    shared = parent.parent / "shared"
    shared.mkdir()
    panel = shared / "face.svg"
    artwork = b'<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100"><rect width="200" height="100"/></svg>'
    panel.write_bytes(artwork)
    panel_url = "/api/local/models/" + entry["id"] + "/panel"
    _, old = request(panel_url)
    assert request(panel_url + "?" + urllib.parse.urlencode({"path": str(panel)})) == (200, old)
    for name in (panel, "../../shared/face.svg"):
        change_path(name)
        assert request(panel_url) == (200, artwork)
        code, error = request(export, "POST", b"")
        assert code == 422 and json.loads(error)["error"] == "nonportable-path"

    disguised = shared / "text.png"
    disguised.write_bytes(b"harmless non-image data")
    # Saving a path does not decode the image. The HTTP endpoint must still
    # decline to return unrelated data even when it has a .png extension.
    change_path(disguised)
    assert request(panel_url)[0] == 404
    assert request("/api/instances/" + entry["id"] + "/panel")[0] == 404
    _, value = request(route)
    draft = json.loads(value)
    draft["general"]["interfacePath"] = str(shared / "missing.png")
    code, error = request(route, "PUT", json.dumps(draft).encode(), {"Content-Type": "application/json"})
    assert code == 422 and json.loads(error) == {"error": "asset", "field": "interfacePath"}, (code, error)

    # The desktop loader can use PNM even though the web endpoint does not
    # serve it. The editor must not use the browser MIME list as a save policy.
    native_panel = shared / "native.ppm"
    native_panel.write_bytes(b"P3\n1 1\n255\n255 0 0\n")
    change_path(native_panel)
    assert request(panel_url)[0] == 404

    # A legal portable asset above the former web-only export limit, but
    # comfortably below the existing web upload budget.
    big = b'<!--' + b'x' * (5*1024*1024) + b'-->' + artwork
    (parent / entry["folder"] / "portable.svg").write_bytes(big)
    change_path("portable.svg")
    status, package = request(export, "POST", b"")
    assert status == 200 and len(big) < len(package) < 16*1024*1024
    status, response = request("/api/local/import", "POST", package,
                               {"X-CasioEmu-Package-Name": "path-roundtrip", "Content-Type": "application/octet-stream"})
    assert status == 201, (status, response)
    assert (parent / "path-roundtrip" / "portable.svg").read_bytes() == big
    print("PASS native asset paths: saved-image preview, portable archive boundaries, >5 MiB roundtrip")


def editor_hardware_smoke(base, parent):
    headers = {"Origin": "https://emu.example", "X-Forwarded-Proto": "https", "Content-Type": "application/json"}

    def call(route, method="GET", body=None):
        req = urllib.request.Request(base + route, headers=headers, method=method,
                                     data=json.dumps(body).encode() if isinstance(body, dict) else body)
        try:
            with urllib.request.urlopen(req, timeout=16) as res:
                return res.status, res.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()

    _, data = call("/api/local/models")
    by_folder = {m["folder"]: m["id"] for m in json.loads(data)["models"]}

    def update(folder, fields, expected=None):
        route = "/api/local/editor/" + by_folder[folder]
        files = [parent / folder / name for name in ("config.json", "config.bin")]
        before = [file.read_bytes() if file.is_file() else None for file in files]
        _, data = call(route)
        draft = json.loads(data)
        draft["general"].update(fields)
        code, result = call(route, "PUT", draft)
        if expected:
            assert code == 422 and json.loads(result) == expected, (folder, code, result)
            assert [file.read_bytes() if file.is_file() else None for file in files] == before
        else:
            assert code == 200, (folder, code, result)
        return json.loads(result)

    flash_error = {"error": "flash-fx5800p", "field": "flashPath"}
    update("fixture-5800p", {"flashPath": ""}, flash_error)
    (parent / "fixture-5800p" / "short.flash").write_bytes(b"x")
    update("fixture-5800p", {"flashPath": "short.flash"}, flash_error)
    update("fixture-5800p", {"name": "Valid 5800P"})

    (parent / "fixture-cwii" / "odd.bin").write_bytes(b"x")
    update("fixture-cwii", {"hardware": 13, "romPath": "odd.bin"},
           {"error": "rom-format", "field": "romPath"})

    (parent / "fixture-eps6009" / "short.flash").write_bytes(bytes(65535))
    update("fixture-eps6009", {"flashPath": "short.flash"},
           {"error": "flash-eps", "field": "flashPath"})
    update("fixture-eps6009", {"name": "Valid 247×93 EPS6009"})
    for folder in ("fixture-5800p", "fixture-eps6009"):
        id = by_folder[folder]
        assert call("/api/local/launch", "POST", id.encode())[0] == 204, folder
        assert call("/api/instances/" + id, "DELETE")[0] == 204, folder
    print("PASS editor hardware preflight: no invalid writes, 5800P and 247x93 EPS6009 launch after save")


def check_launcher_families(models, request):
    template = models / "fixture-cwii"
    cases = [(3, b"ROM 0001"), (3, b"LY712X02"), (3, b"CY123456"), (3, b""), (9, b""), (12, b"")]
    for index, (hw, marker) in enumerate(cases):
        folder = models / f"family-{index}"
        folder.mkdir()
        config = json.loads((template / "config.json").read_bytes())
        config.update(hardware_id=hw, model_name=folder.name, screen_width=192 if hw == 12 else 96,
                      screen_height=64 if hw == 12 else 32)
        (folder / "config.json").write_text(json.dumps(config), encoding="utf-8")
        (folder / "face.svg").write_bytes((template / "face.svg").read_bytes())
        data = bytearray(0x20000)
        pos = 128 if index == 0 else 0x1fff4
        data[pos:pos+len(marker)] = marker
        (folder / "zero.bin").write_bytes(data)
    assert request("/api/local/refresh", "POST", b"")[0] == 204
    rows = {m["folder"]: m for m in json.loads(request("/api/local/models")[1])["models"]}
    editor = json.loads(request("/api/local/editor/" + rows["fixture-cwii"]["id"])[1])
    names = dict(editor["hardwareOptions"])
    selected = [rows[f"family-{i}"] for i in range(len(cases))]
    assert [m["family"] for m in selected] == ["ES", "ESP", "ESP2nd", names[3], names[9], names[12]], selected
    assert all(a["familyOrder"] < b["familyOrder"] for a, b in zip(selected[:3], selected[1:4])), selected
    assert rows["fixture-cwii"]["family"] == names[5]


def model_transfer_smoke(executable, use_classic_entry=True):
    with tempfile.TemporaryDirectory(prefix="casioemu-model-transfer-") as work:
        work = Path(work)
        models = work / "models"
        make_models(models)
        env = {**os.environ, "HOME": str(work), "XDG_CONFIG_HOME": str(work),
               "NO_PROXY": "127.0.0.1,localhost", "no_proxy": "127.0.0.1,localhost"}
        entry = ["headless=1"] if use_classic_entry else []

        @contextmanager
        def service(*args, root=models):
            with socket.socket() as pick:
                pick.bind(("127.0.0.1", 0))
                port = pick.getsockname()[1]
            base = f"http://127.0.0.1:{port}"
            headers = {"Origin": "https://emu.example", "X-Forwarded-Proto": "https"}
            def request(path, method="GET", body=None, **extra):
                req = urllib.request.Request(base + path, data=body, method=method,
                                             headers={**headers, **extra})
                try:
                    with urllib.request.urlopen(req, timeout=3) as res:
                        return res.status, res.read()
                except urllib.error.HTTPError as error:
                    return error.code, error.read()

            command = [str(executable), *entry, f"port={port}", f"models={root}", *args]
            with (work / "service.log").open("w+") as log:
                process = subprocess.Popen(command, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT)
                try:
                    for _ in range(100):
                        assert process.poll() is None, "Service exited during startup"
                        try:
                            if request("/api/local/models")[0] == 200:
                                break
                        except OSError:
                            pass
                        time.sleep(0.05)
                    else:
                        raise AssertionError("Service did not start")
                    yield request
                finally:
                    if process.poll() is None:
                        process.terminate()
                    try:
                        process.wait(8)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                    if process.returncode != 0:
                        log.seek(0)
                        raise AssertionError(log.read())

        def model(request, enabled):
            code, body = request("/api/local/models")
            assert code == 200
            info = json.loads(body)
            assert info["modelTransfer"] is enabled, info["modelTransfer"]
            return next(m["id"] for m in info["models"] if m["folder"] == "fixture-cwii")

        def snapshot():
            return {p.relative_to(models): p.read_bytes() if p.is_file() else None
                    for p in models.rglob("*")}

        def import_package(request, package, name, password=""):
            headers = {"X-CasioEmu-Package-Name": name, "Content-Type": "application/octet-stream"}
            if password:
                headers["X-CasioEmu-Package-Password"] = password
            return request("/api/local/import", "POST", package, **headers)

        for setting, name in (([], "transfer-default"), (["model_transfer=1"], "transfer-explicit")):
            with service(*setting) as request:
                model_id = model(request, True)
                code, package = request("/api/local/export/" + model_id, "POST", b"")
                assert code == 200 and package
                assert import_package(request, package, name)[0] == 201
                assert (models / name / "zero.bin").read_bytes() == (models / "fixture-cwii" / "zero.bin").read_bytes()

        with service("model_transfer=0") as request:
            model_id = model(request, False)
            check_launcher_families(models, request)
            # Replacing a ROM must refresh aliases without renaming the configuration.
            firmware = models / "fixture-svg" / "zero.bin"
            original = firmware.read_bytes()
            for version, names in ((b"LY727X01", ["fx-115ES PLUS", "fx-991ES PLUS C"]),
                                   (b"LY712X02", ["fx-100AU PLUS"]), (b"LY000Z03", [])):
                data = bytearray(original)
                data[0x1fff4:0x1fffc] = version
                firmware.write_bytes(data)
                assert request("/api/local/refresh", "POST", b"")[0] == 204
                rows = json.loads(request("/api/local/models")[1])["models"]
                row = next(m for m in rows if m["folder"] == "fixture-svg")
                assert row["name"] == "fixture-svg" and row["version"] == version.decode(), row
                assert row["romNames"] == names, row
            firmware.write_bytes(original)
            before = snapshot()
            for code, body in (request("/api/local/export/" + model_id, "POST", b""),
                               import_package(request, package, "transfer-blocked")):
                assert code == 403 and json.loads(body) == {"error": "forbidden"}, (code, body)
            assert snapshot() == before, "Disabled transfer changed model files"
            assert request("/api/local/refresh", "POST", b"")[0] == 204
            assert request("/api/local/models/" + model_id + "/panel")[0] == 200
            code, body = request("/api/local/editor/" + model_id)
            assert code == 200 and json.loads(body)["general"]["name"] == "fixture-cwii"
            assert request("/api/local/launch", "POST", model_id.encode())[0] == 204
            assert request("/api/instances/" + model_id, "DELETE")[0] == 204

            code, body = request("/api/service/restart", "POST", b"")
            assert code == 202
            generation = json.loads(body)["generation"]
            for _ in range(100):
                try:
                    code, body = request("/api/service")
                    if code == 200 and json.loads(body)["generation"] != generation:
                        break
                except OSError:
                    pass
                time.sleep(0.05)
            else:
                raise AssertionError("Service did not restart")
            assert model(request, False) == model_id
            assert request("/api/local/export/" + model_id, "POST", b"")[0] == 403
            assert import_package(request, package, "transfer-blocked")[0] == 403
            assert not (models / "transfer-blocked").exists()

        # New installations usually start with no models directory. Check
        # independent missing roots for each importer, using the same valid
        # files/package as the existing positive controls above.
        source = models / "fixture-cwii"
        files = [(name, (source / name).read_bytes()) for name in ("config.json", "face.svg", "zero.bin")]
        files.append(("nested/note.txt", b"synthetic"))
        def raw(request, name="fresh-raw", payload=files):
            header = json.dumps({"folder": name, "files": [[n, len(v)] for n,v in payload]}).encode()
            return request("/api/local/import-files", "POST", header+b"\n"+b"".join(v for _,v in payload),
                           **{"Content-Type": "application/octet-stream"})
        def empty(request):
            assert json.loads(request("/api/local/models")[1])["models"] == []
        def storage_error(result):
            assert result[0] == 503 and json.loads(result[1])["error"] == "model-storage-unavailable", result

        fresh = work / "custom" / "nested" / "models"
        assert not fresh.parent.exists()
        with service(root=fresh) as request:
            empty(request)
            assert fresh.is_dir() and not list(fresh.iterdir()), "startup did not create an empty model directory"
            assert request("/api/local/refresh", "POST", b"")[0] == 204
            assert request("/api/local/import-files", "POST", b"invalid")[0] == 400
            assert not list(fresh.iterdir())
            # A directory removed while the host is running is not recreated
            # by refresh or malformed import, but a valid import can recover.
            fresh.rmdir()
            assert request("/api/local/refresh", "POST", b"")[0] == 204
            assert request("/api/local/import-files", "POST", b"invalid")[0] == 400
            assert not fresh.exists()
            assert raw(request)[0] == 201
            for name, value in files:
                assert (fresh / "fresh-raw" / name).read_bytes() == value
            (fresh / "occupied").write_bytes(b"keep")
            assert raw(request, "occupied")[0] == 201
            assert (fresh / "occupied").read_bytes() == b"keep"
            assert (fresh / "occupied-2" / "zero.bin").read_bytes() == (source / "zero.bin").read_bytes()
            assert len(json.loads(request("/api/local/models")[1])["models"]) == 2
            assert not list(fresh.glob(".import-*"))
            moved = fresh.with_name("moved")
            fresh.rename(moved)
            assert request("/api/local/refresh", "POST", b"")[0] == 204
            empty(request)
            assert not fresh.exists() and (moved / "fresh-raw" / "zero.bin").is_file()

        with service() as request:
            model_id = model(request, True)
            code, encrypted = request("/api/local/export/" + model_id, "POST", b"",
                                      **{"X-CasioEmu-Package-Password": "storage-fixture"})
            assert code == 200 and encrypted
        fresh_package = work / "package-parent" / "models"
        assert not fresh_package.parent.exists()
        with service(root=fresh_package) as request:
            empty(request)
            assert fresh_package.is_dir() and not list(fresh_package.iterdir())
            fresh_package.rmdir()
            assert import_package(request, b"invalid", "bad")[0] == 400
            for password, expected in (("", "password-required"), ("wrong", "password-invalid")):
                code, body = import_package(request, encrypted, "fresh-package", password)
                assert code == 422 and json.loads(body)["error"] == expected, (code,body)
            assert not fresh_package.exists(), "invalid archive/password recreated a directory"
            assert import_package(request, encrypted, "fresh-package", "storage-fixture")[0] == 201
            assert (fresh_package / "fresh-package" / "zero.bin").read_bytes() == (source / "zero.bin").read_bytes()
            assert len(json.loads(request("/api/local/models")[1])["models"]) == 1

        denied = work / "disabled" / "models"
        assert not denied.parent.exists()
        with service("model_transfer=0", root=denied) as request:
            empty(request)
            assert denied.is_dir() and not list(denied.iterdir())
            assert request("/api/local/refresh", "POST", b"")[0] == 204
            assert raw(request)[0] == 403 and import_package(request, package, "blocked")[0] == 403
            assert not list(denied.iterdir()), "disabled transfer wrote a model"
            denied.rmdir()
            assert request("/api/local/refresh", "POST", b"")[0] == 204
            assert raw(request)[0] == 403 and import_package(request, package, "blocked")[0] == 403
            assert not denied.exists()

        conflict = work / "not-a-directory"
        conflict.write_bytes(b"unchanged")
        for root in (conflict, conflict / "models"):
            with service(root=root) as request:
                empty(request)
                storage_error(request("/api/local/refresh", "POST", b""))
                storage_error(raw(request))
                storage_error(import_package(request, package, "blocked"))
                assert conflict.read_bytes() == b"unchanged"

        if os.name != "nt":
            # A configured root symlink to a real directory is supported;
            # removing that link must not recreate it or retain idle entries.
            real_root = work / "real-models"
            real_root.mkdir()
            link = work / "linked-models"
            link.symlink_to(real_root, target_is_directory=True)
            with service(root=link) as request:
                assert raw(request)[0] == 201
                assert (real_root / "fresh-raw" / "zero.bin").is_file()
                link.unlink()
                assert request("/api/local/refresh", "POST", b"")[0] == 204
                empty(request)
                assert not link.exists() and (real_root / "fresh-raw" / "zero.bin").is_file()

            # POSIX permission checks are meaningful when the test runner is
            # unprivileged. Restore permissions before its tempfile cleanup.
            readonly = work / "readonly-models"
            copied = readonly / "fixture-cwii"
            shutil.copytree(source, copied)
            (copied / "config.bin").unlink(missing_ok=True)
            readonly.chmod(0o555)
            copied.chmod(0o555)
            try:
                with service(root=readonly) as request:
                    assert model(request, True)
                    assert request("/api/local/refresh", "POST", b"")[0] == 204
                    if not os.access(readonly, os.W_OK):
                        storage_error(raw(request))
                        storage_error(import_package(request, package, "blocked"))
                        assert not (copied / "config.bin").exists()
            finally:
                readonly.chmod(0o755)
                copied.chmod(0o755)
            parent = work / "readonly-parent"
            parent.mkdir()
            parent.chmod(0o555)
            try:
                if not os.access(parent, os.W_OK):
                    with service(root=parent/"nested"/"models") as request:
                        empty(request)
                        storage_error(raw(request))
                        storage_error(import_package(request, package, "blocked"))
                        assert not list(parent.iterdir())
            finally:
                parent.chmod(0o755)
        print("PASS model storage: startup creates missing roots; raw/package runtime recovery, password and invalid no-write, refresh retirement, disabled, storage conflicts, linked/readonly roots")

        invalid = subprocess.run([str(executable), *entry, "model_transfer=2"], cwd=work, env=env,
                                 capture_output=True, text=True, timeout=8)
        assert invalid.returncode != 0 and "Invalid model_transfer" in invalid.stderr, invalid
    print("PASS model transfer: default and explicit round-trip; disabled forbidden with no writes; rescan, panel, editor, launch and restart")


def run(executable, webroot, use_classic_entry=True, browser=False, api_only=False):
    with tempfile.TemporaryDirectory(prefix="casioemu-smoke-") as work:
        work = Path(work)
        model_dir = work / "models"
        make_models(model_dir)
        if browser:
            make_browser_model(model_dir)
        with socket.socket() as pick:
            pick.bind(("127.0.0.1", 0))
            port = pick.getsockname()[1]
        env = {**os.environ, "HOME": str(work), "XDG_CACHE_HOME": str(work),
               "XDG_CONFIG_HOME": str(work), "XDG_DATA_HOME": str(work),
               "SDL_VIDEODRIVER": "not_a_video_driver", "SDL_AUDIODRIVER": "not_an_audio_driver",
               "NO_PROXY": "127.0.0.1,localhost", "no_proxy": "127.0.0.1,localhost",
               "EMU_URL": f"http://127.0.0.1:{port}", "CASIOEMU_TEST_MODELS": str(model_dir)}
        for key in ("DISPLAY","WAYLAND_DISPLAY","SENTRY_DSN","XDG_RUNTIME_DIR"):
            env.pop(key, None)
        cmd = [str(executable), f"port={port}", f"models={model_dir}"]
        if webroot is not None:
            cmd.append(f"webroot={webroot}")
        if use_classic_entry:
            cmd.append("headless=1")
        with (work / "server.log").open("w+") as log:
            server = subprocess.Popen(cmd, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                for _ in range(100):
                    if server.poll() is not None:
                        raise RuntimeError(f"Server exited: {server.returncode}")
                    try:
                        with urllib.request.urlopen(env["EMU_URL"] + "/api/local/models", timeout=1) as response:
                            assert response.status == 200
                        break
                    except OSError:
                        time.sleep(0.05)
                else:
                    raise RuntimeError("Server failed to advertise HTTP API")
                try:
                    with urllib.request.urlopen(env["EMU_URL"], timeout=1) as response:
                        html = response.read()
                        assert not api_only
                        if webroot is not None:
                            assert html == (webroot / "index.html").read_bytes()
                        else:
                            assert b'id="app"' in html
                except urllib.error.HTTPError as error:
                    assert api_only and error.code == 404
                for test in ("native-boundary.mjs", "headless.mjs"):
                    subprocess.run(["node", str(REPO / "frontend/test" / test)], env=env, cwd=REPO, timeout=45, check=True)
                subprocess.run(["node", "--experimental-strip-types", "--test", "frontend/test/protocol.mjs"],
                               env=env, cwd=REPO, timeout=20, check=True)
                shared_import_lcd_rules(env["EMU_URL"], model_dir)
                model_clone_smoke(env["EMU_URL"], model_dir)
                model_editor_smoke(env["EMU_URL"], model_dir)
                model_asset_path_smoke(env["EMU_URL"], model_dir)
                editor_hardware_smoke(env["EMU_URL"], model_dir)
                if browser:
                    # The Chromium test may pause only a worker owned by this
                    # harness, to deterministically test a late graceful exit.
                    env["CASIOEMU_TEST_SERVER_PID"] = str(server.pid)
                    env["CASIOEMU_TEST_PAUSED_PID"] = str(work / "paused-worker.pid")
                    subprocess.run(["node", "frontend/test/model-options.mjs"],
                                   env=env, cwd=REPO, timeout=45, check=True)
                    subprocess.run(["node", "frontend/test/model-editor-native.mjs"],
                                   env=env, cwd=REPO, timeout=65, check=True)
                    subprocess.run(["node", "frontend/test/model-editor-extra.mjs"],
                                   env=env, cwd=REPO, timeout=95, check=True)
                assert not list(model_dir.rglob(".casioemu-session.lock")), "Unexpected model writer lock file"
            finally:
                # If the Node test itself timed out after pausing its own
                # child, make sure that worker can still shut down normally.
                if browser and server.poll() is None:
                    try:
                        child = int((work / "paused-worker.pid").read_text())
                        status = Path(f"/proc/{child}/status").read_text()
                        if f"PPid:\t{server.pid}\n" in status:
                            os.kill(child, signal.SIGCONT)
                    except (OSError, ValueError):
                        pass
                if server.poll() is None:
                    server.terminate()
                try:
                    server.wait(10)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait()
                log.seek(0)
                print(log.read()[-2000:])
            assert server.returncode == 0
        print("PASS HTTP, WebSocket, SVG, resumed RAM/Flash, snapshots, buzzer and isolation")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--webroot", type=Path, default=None)
    parser.add_argument("--server-only", action="store_true")
    parser.add_argument("--api-only", action="store_true", help="expect a build without embedded or external HTML")
    parser.add_argument("--browser", action="store_true",
                        help="also exercise the served Vue app (requires Playwright)")
    args = parser.parse_args()
    if args.api_only and (args.webroot or args.browser):
        parser.error("--api-only cannot be used with --browser or --webroot")
    model_transfer_smoke(args.executable.resolve(), not args.server_only)
    run(args.executable.resolve(), args.webroot and args.webroot.resolve(), not args.server_only, args.browser, args.api_only)
