"""Drive the actual GTK or Cocoa desktop executable using synthetic firmware."""
import argparse
import base64
from contextlib import contextmanager
import errno
import json
from http.server import BaseHTTPRequestHandler, HTTPServer
import os
from pathlib import Path
import secrets
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
from urllib.parse import unquote, urlsplit

from native_server_smoke import make_browser_model, make_models

def live_group_members(group):
    # A reaped host can leave WebKit subprocesses alive. Zombies cannot
    # write anything and may await reaping by the runner's init process.
    # Darwin can return EPERM from killpg even for a zombie-only group;
    # use the process table to determine whether any member is still alive.
    rows = subprocess.check_output(["ps", "-axo", "pid=,pgid=,stat="], text=True, timeout=3)
    members = []
    for line in rows.splitlines():
        if not line.strip():
            continue
        pid, pgid, state = line.split()
        if int(pgid) == group and not state.startswith(("Z", "X")):
            members.append(int(pid))
    return members


def wait_for_group(process, timeout):
    deadline = time.monotonic() + timeout
    while True:
        exited = process.poll() is not None
        if exited and not live_group_members(process.pid):
            return True
        if time.monotonic() >= deadline:
            return False
        time.sleep(0.05)


def signal_group(process, sig):
    try:
        os.killpg(process.pid, sig)
    except ProcessLookupError:
        pass
    except PermissionError as error:
        # The last live member may have exited just before the signal.
        # Do not suppress a real permission failure or a failed ps query.
        if error.errno != errno.EPERM or live_group_members(process.pid):
            raise


def stop_group(process, term_timeout=5, kill_timeout=5):
    # On failure, terminate our entire isolated session group even when
    # its leader has already exited. Never signal the CI runner's group.
    try:
        if wait_for_group(process, 0):
            return
        for sig, timeout in ((signal.SIGTERM, term_timeout), (signal.SIGKILL, kill_timeout)):
            signal_group(process, sig)
            if wait_for_group(process, timeout):
                return
        raise RuntimeError(f"Test process group did not stop: {live_group_members(process.pid)}")
    except Exception:
        # Failure of the process-table diagnostic must not leave the
        # test app running or be mistaken for successful teardown.
        signal_group(process, signal.SIGKILL)
        process.wait(timeout=kill_timeout)
        raise


def cleanup_profile(directory, timeout=5):
    # WebKit services (e.g. Cocoa's separate XPC processes) can finish
    # profile writes asynchronously. Retry only a raced directory removal;
    # propagate other errors and any persistent failure.
    deadline = time.monotonic() + timeout
    warned = False
    while True:
        try:
            directory.cleanup()
            return
        except OSError as error:
            if error.errno != errno.ENOTEMPTY or time.monotonic() >= deadline:
                raise
            if not warned:
                print("Waiting for a late WebKit profile update during cleanup", file=sys.stderr, flush=True)
                warned = True
            time.sleep(min(0.05, max(0, deadline - time.monotonic())))


@contextmanager
def temporary_profile():
    directory = tempfile.TemporaryDirectory(prefix="casioemu-webkit-")
    try:
        yield directory.name
    finally:
        cleanup_profile(directory)


# Each generated program first stores a different marker into ordinary RAM,
# then runs the existing benign LCD/key fixture. A normal worker exit saves it.
EXIT_MODELS = {"fixture-exit-direct": 0x41, "fixture-exit-first": 0x52, "fixture-exit-second": 0x63}
EXIT_RAM_OFFSET = 0x100


def make_exit_models(models):
    originals = {}
    for folder, marker in EXIT_MODELS.items():
        dest = models / folder
        shutil.copytree(models / "fixture-browser", dest)
        config = dest / "config.json"
        data = json.loads(config.read_text(encoding="utf-8"))
        data["model_name"] = folder
        config.write_text(json.dumps(data), encoding="utf-8")
        originals[folder] = config.read_bytes()
        romfile = dest / data["rom_path"]
        rom = bytearray(romfile.read_bytes())
        # Initial PC -> generated marker routine -> original fixture boot.
        struct.pack_into("<H", rom, 2, 0x300)
        struct.pack_into("<5H", rom, 0x300, marker, 0x9011, 0x9100, 0xF000, 0x100)
        romfile.write_bytes(rom)
    return originals


def run(exe, dist, logs, launcher_exit=False):
    logs.mkdir(parents=True, exist_ok=True)
    prefix = "/" + secrets.token_hex(16) + "/"
    pixel = base64.b64decode("R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==")
    seen = set()

    class Report(BaseHTTPRequestHandler):
        def do_GET(self):
            path = urlsplit(self.path).path
            if not path.startswith(prefix):
                return self.send_error(404)
            stage = unquote(path[len(prefix):])
            if stage == "debugger-ready?":
                ready = "debugger" in seen
            elif stage.startswith("await:"):
                ready = stage.removeprefix("await:") in seen
            else:
                if launcher_exit and stage == "loaded /" and "direct window closing" not in seen:
                    stage = "error launcher opened before direct emulator closed"
                print(stage, flush=True)
                seen.add(stage)
                with (logs / "steps.log").open("a", encoding="utf-8") as steps:
                    print(stage, file=steps)
                ready = True
            self.send_response(200 if ready else 204)
            self.send_header("Content-Type", "image/gif")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            if ready:
                self.wfile.write(pixel)

        def log_message(self, *args):
            pass

    with temporary_profile() as directory, HTTPServer(("127.0.0.1", 0), Report) as server:
        root = Path(directory)
        # Exercise the default model path without modifying the signed build artifact.
        models = root / "models"
        if sys.platform == "darwin":
            bundle = exe.parents[2]
            if bundle.suffix != ".app":
                raise ValueError("Expected an executable inside a macOS app bundle")
            copy = root / bundle.name
            shutil.copytree(bundle, copy, symlinks=True)
            exe = copy / exe.relative_to(bundle)
            models = exe.parent / "models"
        make_models(models)
        make_browser_model(models)
        originals = make_exit_models(models) if launcher_exit else {}
        # A fading key-down frame can otherwise masquerade as a key release.
        config = models.parent / "config"
        config.mkdir(exist_ok=True)
        (config / "lcd.json").write_text('{"ghosting":false,"fps":30}', encoding="utf-8")
        web = root / "site"
        shutil.copytree(dist, web)
        endpoint = f"http://127.0.0.1:{server.server_port}{prefix}"
        script = Path(__file__).with_suffix(".js").read_text(encoding="utf-8")
        index = web / "index.html"
        html = index.read_text(encoding="utf-8")
        require_binary = sys.platform.startswith("linux")
        script = script.replace("__REPORT_URL__", endpoint).replace("__REQUIRE_BINARY__", "yes" if require_binary else "no")
        script = script.replace("__LAUNCHER_EXIT__", "yes" if launcher_exit else "no")
        index.write_text(html.replace("<head>", "<head><script>" + script + "</script>", 1), encoding="utf-8")
        server.timeout = 0.25
        env = dict(os.environ, HOME=str(root), CFFIXED_USER_HOME=str(root),
                   XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"),
                   XDG_CONFIG_HOME=str(root / "config"), XDG_STATE_HOME=str(root / "state"))
        if sys.platform == "darwin":
            env["SENTRY_DSN"] = "http://0123456789abcdef0123456789abcdef@127.0.0.1:1/1"
        if require_binary:
            opener = root / "test-bin" / "xdg-open"
            opener.parent.mkdir()
            opener.write_text('#!/bin/sh\nprintf "%s\\n" "$1" > "$CASIOEMU_TEST_OPEN_LOG_DIR"\n', encoding="utf-8")
            opener.chmod(0o700)
            open_log_path = root / "opened-log-directory.txt"
            env.update(PATH=str(opener.parent) + os.pathsep + env.get("PATH", ""),
                       CASIOEMU_TEST_OPEN_LOG_DIR=str(open_log_path))
        with (logs / "host.log").open("wb") as log:
            command = [exe, f"webroot={web}"]
            if launcher_exit:
                command.append(f"model={models / 'fixture-exit-direct'}")
            process = subprocess.Popen(command, cwd=root, env=env, stdout=log,
                                       stderr=subprocess.STDOUT, start_new_session=True)
            try:
                deadline = time.monotonic() + 75
                if launcher_exit:
                    required = {"direct ready", "direct window closing", "launcher restored with direct worker running",
                                "fixture-exit-first ready", "fixture-exit-second ready", "exit debugger ready",
                                "all three workers running", "launcher native close cancelled",
                                "launcher dirty close cancelled", "launcher exit confirmed"}
                else:
                    required = {"launcher", "diagnostics", "lcd", "debugger", "stop cancelled",
                                "stop confirmation", "stopped", "launcher close confirmation"}
                while not required.issubset(seen):
                    if process.poll() is not None or time.monotonic() >= deadline or any(
                            step.startswith("error ") for step in seen):
                        raise RuntimeError(f"exit={process.poll()}, missing={required - seen}, received={seen}")
                    server.handle_request()
                if require_binary:
                    for path in ("/emu/", "/debugger/"):
                        if not any(step.startswith(f"binary {path} ") for step in seen):
                            raise RuntimeError(f"{path} did not report real binary packets")
                # The ordinary smoke closes the last launcher after stopping its
                # worker. The launcher-exit case still owns three live workers,
                # including one without a native emulator window.
                if launcher_exit:
                    # Keep receiving reports during shutdown: an unexpected
                    # emulator close prompt is reported only after confirmation.
                    deadline = time.monotonic() + 15
                    while process.poll() is None:
                        if any(step.startswith("error ") for step in seen) or time.monotonic() >= deadline:
                            raise RuntimeError(f"Desktop host did not exit cleanly: received={seen}")
                        server.handle_request()
                    status = process.returncode
                    server.handle_request()  # Drain a report already pending at exit.
                    if any(step.startswith("error ") for step in seen):
                        raise RuntimeError(f"Unexpected report during launcher exit: received={seen}")
                else:
                    status = process.wait(timeout=15)
                if status != 0:
                    raise RuntimeError(f"Desktop host did not exit cleanly: {status}")
                if not wait_for_group(process, 5):
                    raise RuntimeError(f"WebKit helpers still running: {live_group_members(process.pid)}")
                if sys.platform == "darwin":
                    database = root / "Library/Caches/CasioEmu/sentry"
                    assert database.is_dir() and any(database.iterdir()), "missing Sentry database"
                    assert not any((base / ".sentry").exists() for base in (root, exe.parent))
                    for pattern in ("host*.log", "worker-*.log"):
                        files = list((exe.parent / "logs").rglob(pattern))
                        assert any(b"Crash reporting initialized" in path.read_bytes() for path in files), files
                    print("PASS host and worker initialized Sentry under the temporary user cache")
                if launcher_exit:
                    for folder, marker in EXIT_MODELS.items():
                        saved = (models / folder / "ram.dmp").read_bytes()
                        assert saved[EXIT_RAM_OFFSET] == marker, f"{folder} did not persist RAM"
                        assert (models / folder / "config.json").read_bytes() == originals[folder], f"{folder} changed during cancelled/discarded edit"
                    print("PASS all three workers saved their distinct RAM markers and model files remain unchanged")
                elif require_binary:
                    assert open_log_path.read_text(encoding="utf-8").strip() == str(root / "logs"), "wrong log folder"
                    print("PASS native log folder action dispatched to the actual logging root")
            except Exception:
                image = str(logs / "desktop.png")
                cmd = ["screencapture", "-x", image] if sys.platform == "darwin" else ["import", "-window", "root", image]
                if os.environ.get("GITHUB_ACTIONS") == "true" and shutil.which(cmd[0]):
                    try:
                        subprocess.run(cmd, timeout=10, check=False)
                    except (OSError, subprocess.TimeoutExpired) as error:
                        print(f"Cannot capture failure screenshot: {error}", file=sys.stderr)
                print((logs / "host.log").read_text(encoding="utf-8", errors="replace")[-4000:])
                raise
            finally:
                stop_group(process)
    # Do not announce success before the app and profile have been cleaned up.
    if launcher_exit:
        print("PASS direct shortcut, reopened launcher, cancelled dirty close and confirmed entire-application exit")
    else:
        print("PASS launcher, native IPC, LCD key down/up, debugger and worker stop")
    print("PASS graceful host/helper shutdown and temporary profile cleanup")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("dist", type=Path)
    parser.add_argument("--logs", type=Path, default=Path("webkit-logs"))
    parser.add_argument("--launcher-exit-only", action="store_true")
    args = parser.parse_args()
    exe, dist, logs = args.executable.resolve(), args.dist.resolve(), args.logs.resolve()
    if not args.launcher_exit_only:
        run(exe, dist, logs)
    run(exe, dist, logs / "launcher-exit", launcher_exit=True)
