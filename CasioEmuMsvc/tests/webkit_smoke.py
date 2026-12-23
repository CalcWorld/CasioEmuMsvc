"""Drive the actual GTK or Cocoa desktop executable using synthetic firmware."""
import argparse
import base64
from http.server import BaseHTTPRequestHandler, HTTPServer
import os
from pathlib import Path
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.parse import unquote, urlsplit

from native_server_smoke import make_browser_model, make_models


def run(exe, dist, logs):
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
            if stage != "debugger-ready?":
                print(stage, flush=True)
                seen.add(stage)
                with (logs / "steps.log").open("a", encoding="utf-8") as steps:
                    print(stage, file=steps)
            ready = stage != "debugger-ready?" or "debugger" in seen
            self.send_response(200 if ready else 204)
            self.send_header("Content-Type", "image/gif")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            if ready:
                self.wfile.write(pixel)

        def log_message(self, *args):
            pass

    with tempfile.TemporaryDirectory() as directory, HTTPServer(("127.0.0.1", 0), Report) as server:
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
        web = root / "site"
        shutil.copytree(dist, web)
        endpoint = f"http://127.0.0.1:{server.server_port}{prefix}"
        script = Path(__file__).with_suffix(".js").read_text(encoding="utf-8")
        index = web / "index.html"
        html = index.read_text(encoding="utf-8")
        require_binary = sys.platform.startswith("linux")
        script = script.replace("__REPORT_URL__", endpoint).replace("__REQUIRE_BINARY__", "yes" if require_binary else "no")
        index.write_text(html.replace("<head>", "<head><script>" + script + "</script>", 1), encoding="utf-8")
        server.timeout = 0.25
        env = dict(os.environ, HOME=str(root), CFFIXED_USER_HOME=str(root),
                   XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"))
        with (logs / "host.log").open("wb") as log:
            process = subprocess.Popen([exe, f"webroot={web}"],
                                       cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                deadline = time.monotonic() + 75
                required = {"launcher", "lcd", "debugger", "stopped"}
                while not required.issubset(seen):
                    if process.poll() is not None or time.monotonic() >= deadline or any(
                            step.startswith("error ") for step in seen):
                        raise RuntimeError(f"exit={process.poll()}, missing={required - seen}, received={seen}")
                    server.handle_request()
                if require_binary:
                    for path in ("/emu/", "/debugger/"):
                        if not any(step.startswith(f"binary {path} ") for step in seen):
                            raise RuntimeError(f"{path} did not report real binary packets")
                print("PASS launcher, native IPC, LCD key down/up, debugger and worker stop")
            except Exception:
                image = str(logs / "desktop.png")
                cmd = ["screencapture", "-x", image] if sys.platform == "darwin" else ["import", "-window", "root", image]
                if os.environ.get("GITHUB_ACTIONS") == "true" and shutil.which(cmd[0]):
                    subprocess.run(cmd, timeout=10, check=False)
                print((logs / "host.log").read_text(encoding="utf-8", errors="replace")[-4000:])
                raise
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("dist", type=Path)
    parser.add_argument("--logs", type=Path, default=Path("webkit-logs"))
    args = parser.parse_args()
    run(args.executable.resolve(), args.dist.resolve(), args.logs.resolve())
