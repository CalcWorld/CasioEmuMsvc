"""Exercise the real native server against generated models, never user ROMs.

Usage: python3 CasioEmuMsvc/tests/native_server_smoke.py /path/to/CasioEmuMsvc
Requires Node.js with WebSocket support and the installed frontend dependencies.
"""
import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time
import urllib.request
import urllib.error

REPO = Path(__file__).resolve().parents[2]


def make_models(parent):
    rect = lambda x, y, w, h: dict(x=x, y=y, w=w, h=h)
    sprite = lambda area: dict(src=area, dest=area)
    for name, hw in (("fixture-cwii", 5), ("fixture-svg", 5), ("fixture-5800p", 6)):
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
        if hw == 6:
            config["flash_path"] = "flash.dmp"
            (folder / "flash.dmp").write_bytes(bytes([255]) * 0x80000)
        (folder / "config.json").write_text(json.dumps(config))
        (folder / "face.svg").write_text("".join(pieces) + "</svg>")
        (folder / "zero.bin").write_bytes(bytes(0x80000))


def run(executable, webroot, use_classic_entry=True):
    with tempfile.TemporaryDirectory(prefix="casioemu-smoke-") as work:
        work = Path(work)
        model_dir = work / "models"
        make_models(model_dir)
        if webroot is None:
            webroot = work / "web"
            webroot.mkdir()
            (webroot / "index.html").write_text("<!doctype html><title>Smoke</title>")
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
        cmd = [str(executable), f"ws={port}", f"models={model_dir}", f"webroot={webroot}"]
        if use_classic_entry:
            cmd.append("headless=1")
        with (work / "server.log").open("w+") as log:
            server = subprocess.Popen(cmd, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                for _ in range(100):
                    if server.poll() is not None:
                        raise RuntimeError(f"Server exited: {server.returncode}")
                    try:
                        with urllib.request.urlopen(env["EMU_URL"], timeout=1) as response:
                            assert response.read() == (webroot / "index.html").read_bytes()
                        break
                    except OSError:
                        time.sleep(0.05)
                else:
                    raise RuntimeError("Server failed to advertise HTTP static files")
                if os.name == "posix":
                    import fcntl
                    with urllib.request.urlopen(env["EMU_URL"] + "/api/local/models") as response:
                        listing = json.load(response)["models"]
                    target = next(m for m in listing if m["folder"] == "fixture-cwii")
                    with (model_dir / "fixture-cwii" / ".casioemu-session.lock").open("w") as lease:
                        fcntl.flock(lease, fcntl.LOCK_EX | fcntl.LOCK_NB)
                        request = urllib.request.Request(env["EMU_URL"] + "/api/local/launch", data=target["id"].encode(), method="POST")
                        try:
                            with urllib.request.urlopen(request, timeout=15):
                                raise AssertionError("Server started a second writer")
                        except urllib.error.HTTPError as error:
                            assert error.code == 503, error.code
                        print("PASS competing model writer rejected")
                for test in ("native-boundary.mjs", "headless.mjs"):
                    subprocess.run(["node", str(REPO / "frontend/test" / test)], env=env, cwd=REPO, timeout=45, check=True)
            finally:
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
    args = parser.parse_args()
    run(args.executable.resolve(), args.webroot and args.webroot.resolve(), not args.server_only)
