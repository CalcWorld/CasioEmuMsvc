"""Exercise restored diagnostic fields via a real native host and workers.

Use only generated ROMs/models and a test plugin; never serve private files.
Run in a loopback-only network namespace. Pass --debug for a Debug executable.
The plugin fixtures require a POSIX C compiler, Node.js with WebSocket support,
and the installed frontend dependencies. They are generated for this test only.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time

from diagnostic_server_smoke import Server, request, wait
from native_server_smoke import make_models


def firmware(path, bad_sum=False):
    rom = bytearray(0x80000)
    struct.pack_into("<HH", rom, 0, 0xf000, 0x0100)
    # One intentionally unknown instruction, then one unmapped bus write.
    # End in a valid branch, so no repeated diagnostic flood is generated.
    boot = (0x800f, 0x005a, 0xe37f, 0x9011, 0x1234, 0xf000, 0x010a)
    struct.pack_into(f"<{len(boot)}H", rom, 0x100, *boot)
    rom[0x5ffee:0x5fff6] = b"EYDIAG01"
    rom[0x5fff8:0x60000] = bytes.fromhex("0123456789abcdef")
    def words(data):
        return sum(v[0] for v in struct.iter_unpack("<H", data))
    actual = -(words(rom[:0xfc00]) + words(rom[0x10000:0x5fff6])) & 0xffff
    target = actual ^ int(bad_sum)
    struct.pack_into("<H", rom, 0x5fff6, target)
    path.write_bytes(rom)
    return f"Target SUM:  {target:02x} ,Calculated SUM: {actual:02x}"


def launch(server, folder):
    model = next(m for m in server.get("/api/local/models")["models"] if m["folder"] == folder)
    old = set(server.session.glob(f"worker-{model['id']}-*.log"))
    request(server.base + "/api/local/launch", "POST", model["id"].encode(), 204)
    def new_log():
        paths = set(server.session.glob(f"worker-{model['id']}-*.log")) - old
        return next(iter(paths)) if paths else None
    wait(new_log)
    log = new_log()
    wait(lambda: "Model initialized" in log.read_text())
    return model["id"], log


def stop(server, instance):
    request(server.base + f"/api/instances/{instance}", "DELETE", status=204)



# Ordinary, deliberately distinct error text supplied only by synthetic plugins.
# Percent signs and punctuation also verify that plugin text remains data, not a
# logger format string.
PLUGIN_ERRORS = {
    "InitError": "Synthetic initialization failure: 100% fixture",
    "TickError": "Synthetic tick failure: timer [fixture]",
    "EventError": "Synthetic event failure: hook (fixture)",
    "SampleError": "Synthetic sample failure: channel {fixture}",
    "ActionError": "Synthetic action failure: operation %s (fixture)",
}


def plugins(root):
    tab = {"title": "Synthetic", "renderer": "divkit", "stream": True}
    fixtures = {
        "MissingLibrary": None,
        "InitError": {"init": {"$error": PLUGIN_ERRORS["InitError"]}},
        "TickError": {"init": {"tick": True, "tab": tab}, "tick": {"$error": PLUGIN_ERRORS["TickError"]}},
        "EventError": {"init": {"tab": tab}, "event": {"$error": PLUGIN_ERRORS["EventError"]}},
        "SampleError": {"init": {"tab": tab}},
        "ActionError": {"init": {"tab": tab}},
        "InvalidSample": {"init": {"tab": tab}, "sample": []},
        "MalformedSample": {"init": {"tab": tab}},
    }
    sdk = Path(__file__).resolve().parents[2] / "Plugins" / "sdk"
    for name, replies in fixtures.items():
        directory = root / "plugins" / name
        directory.mkdir(parents=True)
        (directory / "plugin.json").write_text(json.dumps(dict(
            id=name, abi=1, version="1", author="Synthetic",
            description="Synthetic", scope="instance", enabled=True, settings={},
            platforms=["windows", "linux", "macos", "android"]
        )))
        if replies is None:
            continue
        source = root / (name + ".c")
        code = [
            '#include <string.h>',
            '#define CE_PLUGIN',
            '#include "Plugin.h"',
            'CE_EXPORT const char* casio_plugin_v1(const CE_Host* host, const char* method, const char* args) {',
            '    (void)host; (void)args;',
        ]
        def reply(method, data, condition=""):
            code.append('    if (!strcmp(method,' + json.dumps(method) + ')' + condition
                        + ') return ' + json.dumps(json.dumps(data)) + ';')
        if name == "EventError":
            # Register an actual instruction hook, then fail in its callback.
            code.append('    if (!strcmp(method,"init")) (void)host->request(host->context,"hooks",'+json.dumps('["instruction"]')+');')
        for method, data in replies.items():
            reply(method, data)
        if name == "SampleError":
            reply("sample", {"$error": PLUGIN_ERRORS[name]}, ' && strstr(args,' + json.dumps('"key":"bad"') + ')')
            reply("sample", {"value": "sample recovered"})
        if name == "ActionError":
            reply("action", {"$error": PLUGIN_ERRORS[name]}, ' && strstr(args,' + json.dumps('"action":"fail"') + ')')
            reply("action", {"value": "action recovered"})
        if name == "MalformedSample":
            code.append('    if (!strcmp(method,"sample")) return "{malformed fixture";')
        code.extend(('    return "{}";', '}'))
        source.write_text("\n".join(code) + "\n")
        subprocess.run([os.environ.get("CC", "cc"), "-shared", "-fPIC", "-I", str(sdk),
                        str(source), "-o", str(directory / (name + ".so"))], check=True)


def check_plugin_errors(guest, instance, log):
    # Existing HTTP failure details and WebSocket replies must retain the
    # original text, while the restored diagnostic export reports it too.
    expected_failures = {
        "MissingLibrary": "Cannot load plugin or resolve casio_plugin_v1",
        "InitError": PLUGIN_ERRORS["InitError"],
        "TickError": "tick: " + PLUGIN_ERRORS["TickError"],
        "EventError": "event: " + PLUGIN_ERRORS["EventError"],
    }
    def failures_reported():
        items = {item["id"]: item for item in guest.get("/api/plugins")}
        return all(items[name].get("failure") == "fixture-cwii: " + reason
                   for name, reason in expected_failures.items())
    wait(failures_reported)
    repo = Path(__file__).resolve().parents[2]
    result = subprocess.run(["node", str(repo / "frontend/test/diagnostic-plugin-errors.mjs"),
                             guest.base, instance, json.dumps(PLUGIN_ERRORS)],
                            capture_output=True, text=True, check=True, timeout=25)
    malformed = json.loads(result.stdout)["malformed"]
    expected_logs = [
        "MissingLibrary: initialization failed: " + expected_failures["MissingLibrary"],
        "InitError: initialization failed: " + PLUGIN_ERRORS["InitError"],
        "TickError: tick: " + PLUGIN_ERRORS["TickError"],
        "EventError: event: " + PLUGIN_ERRORS["EventError"],
        "SampleError: sample: " + PLUGIN_ERRORS["SampleError"],
        "ActionError: action: " + PLUGIN_ERRORS["ActionError"],
        "InvalidSample: sample: Invalid plugin sample",
        "MalformedSample: sample: " + malformed,
    ]
    # Snapshot should already contain the complete errors when each API reply
    # is received (the logger flushes synchronously).
    local_text, exported_text = log.read_text(), guest.export()
    for message in expected_logs:
        assert message in local_text, "worker log missing original plugin error: " + message
        assert message in exported_text, "diagnostic export missing original plugin error: " + message
    print("PASS original plugin init, tick, event, sample, action and JSON errors; API replies unchanged")

def verify(exe, webroot, server_only, debug):
    with tempfile.TemporaryDirectory(prefix="casioemu-diagnostic-details-") as temporary:
        root = Path(temporary)
        models = root / "models"
        make_models(models)
        rom = models / "fixture-cwii/zero.bin"
        good = firmware(rom)


        # A private executable directory ensures no installed plugins are
        # used and no user plugin files are read or overwritten.
        bin_dir = root / "bin"
        bin_dir.mkdir()
        binary = bin_dir / exe.name
        shutil.copy2(exe, binary)
        if os.name != "nt":
            plugins(bin_dir)
        guest = Server(binary, root, models, webroot, True, server_only)
        try:
            instance, log = launch(guest, "fixture-cwii")
            wait(lambda: good in log.read_text())
            assert "Model:       EYDIAG01" in log.read_text()
            assert "CalcID:      efcdab8967452301" in log.read_text()
            cpu = "Unknown Inst at 0x100: 800f"
            mmu = "Unmapped write: 7f1234 <- 5a"
            if debug:
                wait(lambda: cpu in log.read_text() and mmu in log.read_text())
            else:
                time.sleep(.1)
                assert cpu not in log.read_text() and mmu not in log.read_text()
            if os.name != "nt":
                check_plugin_errors(guest, instance, log)
            stop(guest, instance)

            bad = firmware(rom, bad_sum=True)
            instance, log = launch(guest, "fixture-cwii")
            wait(lambda: bad in log.read_text() and "SUM NG!" in log.read_text())
            stop(guest, instance)

            # A rejected hardware command is just the historical single
            # command byte, not a read or dump of the flash image.
            flash_rom = bytearray(0x80000)
            struct.pack_into("<HH", flash_rom, 0, 0x8ffe, 0x0100)
            code = (0x0037, 0xe308, 0x9011, 0x0042, 0xf000, 0x0108)
            struct.pack_into(f"<{len(code)}H", flash_rom, 0x0100, *code)
            (models / "fixture-5800p/zero.bin").write_bytes(flash_rom)
            instance, log = launch(guest, "fixture-5800p")
            command = "Unknown command: 00042 = 37"
            if debug:
                wait(lambda: command in log.read_text())
            else:
                time.sleep(.1)
                assert command not in log.read_text()
            stop(guest, instance)

            text = guest.export()
            assert good in text and bad in text and "CalcID:      efcdab8967452301" in text
            assert str(root) not in text
            if os.name != "nt":
                assert "MissingLibrary: initialization failed: Cannot load plugin or resolve casio_plugin_v1" in text
                assert "InitError: initialization failed: " + PLUGIN_ERRORS["InitError"] in text
                assert "TickError: tick: " + PLUGIN_ERRORS["TickError"] in text
                assert "EventError: event: " + PLUGIN_ERRORS["EventError"] in text
            assert (cpu in text) == debug and (mmu in text) == debug and (command in text) == debug

            # A model that was valid when catalogued can become unusable
            # before a worker loads it. Test the existing failure path without
            # changing catalog scan rules or launching an invalid model on a
            # real service.
            def fail(folder, modify, expected):
                model = next(m for m in guest.get("/api/local/models")["models"] if m["folder"] == folder)
                config = models / folder / "config.json"
                modify(config)
                # Ensure the invalid source wins over the generated cache.
                cache = config.with_name("config.bin")
                if cache.exists():
                    cache.unlink()
                request(guest.base + "/api/local/launch", "POST", model["id"].encode(), 503)
                wait(lambda: expected in guest.export())
                wait(lambda: next(m for m in guest.get("/api/local/models")["models"]
                                  if m["id"] == model["id"])["state"] == "off")

            def bad_board(config):
                board = json.loads(config.read_text())
                board["rom_path"] = str(root / "SYNTHETIC_PRIVATE_ABSOLUTE_PARENT/missing.bin")
                config.write_text(json.dumps(board))

            fail("fixture-svg", bad_board, "The ROM image referenced by config.json was not found: missing.bin")

            def bad_board_windows(config):
                board = json.loads(config.read_text())
                # A model copied from another OS may retain backslashes even
                # when the current host's filesystem treats them literally.
                board["rom_path"] = r"C:\Users\SYNTHETIC_PRIVATE_WINDOWS_PARENT\missing-win.bin"
                config.write_text(json.dumps(board))

            fail("fixture-svg", bad_board_windows,
                 "The ROM image referenced by config.json was not found: missing-win.bin")
            fail("fixture-eps6009", lambda p: p.write_text('{"name":SYNTHETIC_PRIVATE_JSON_TOKEN}'),
                 "JSON parse error")
            text = guest.export()
            assert "SYNTHETIC_PRIVATE_ABSOLUTE_PARENT" not in text
            assert "SYNTHETIC_PRIVATE_WINDOWS_PARENT" not in text
            assert "SYNTHETIC_PRIVATE_JSON_TOKEN" not in text
            assert str(root) not in text
            print("PASS actual ROM version, CalcID, matching/mismatched checksums, safe model reasons, original plugin errors and anonymous export")
            print("PASS historical CPU/MMU/Flash diagnostics " + ("present in Debug" if debug else "suppressed in Release"))
        finally:
            guest.stop()


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("executable", type=Path)
    p.add_argument("--webroot", type=Path)
    p.add_argument("--server-only", action="store_true")
    p.add_argument("--debug", action="store_true")
    args = p.parse_args()
    verify(args.executable.resolve(), args.webroot and args.webroot.resolve(),
           args.server_only, args.debug)
