"""Run the actual local debugger protocol against disposable public test ROMs."""
import argparse
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time
import urllib.request

from debugger_parity_fixtures import make_parity_models

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("executable",type=Path)
parser.add_argument("--webroot",type=Path,required=True)
parser.add_argument("--browser",action="store_true")
parser.add_argument("--baseline",action="store_true")
parser.add_argument("--bench",action="store_true")
args=parser.parse_args()
repo=Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix="casioemu-debug-rules-") as tmp:
    work=Path(tmp)
    models=work/"models"
    make_parity_models(models)
    with socket.socket() as pick:
        pick.bind(("127.0.0.1",0))
        port=pick.getsockname()[1]
    env=dict(os.environ,HOME=str(work),XDG_CACHE_HOME=str(work),
             XDG_CONFIG_HOME=str(work),XDG_DATA_HOME=str(work),XDG_STATE_HOME=str(work),
             NO_PROXY="127.0.0.1,localhost",no_proxy="127.0.0.1,localhost",
             EMU_URL=f"http://127.0.0.1:{port}",
             DEBUG_RULES_BASELINE=str(int(args.baseline)),DEBUG_RULES_BENCH=str(int(args.bench)),
             DEBUG_RULES_BROWSER=str(int(args.browser)))
    for key in ("DISPLAY","WAYLAND_DISPLAY","SENTRY_DSN","XDG_RUNTIME_DIR"):
        env.pop(key,None)
    cmd=[str(args.executable.resolve()),"headless=1","host=127.0.0.1",f"port={port}",
         f"models={models}",f"webroot={args.webroot.resolve()}"]
    with (work/"host.log").open("w+") as log:
        server=subprocess.Popen(cmd,cwd=work,env=env,stdout=log,stderr=subprocess.STDOUT)
        try:
            for _ in range(100):
                if server.poll() is not None:raise RuntimeError("Server exited")
                try:
                    with urllib.request.urlopen(env["EMU_URL"]+"/api/local/models",timeout=1) as response:
                        assert response.status==200
                    break
                except OSError:time.sleep(.05)
            else:raise RuntimeError("Server did not start")
            subprocess.run(["node",str(repo/"frontend/test/debug-rules.mjs")],
                           cwd=repo,env=env,timeout=150,check=True)
        except Exception:
            log.seek(0)
            print(log.read()[-4000:])
            raise
        finally:
            if server.poll() is None:server.terminate()
            try:server.wait(10)
            except subprocess.TimeoutExpired:server.kill();server.wait()
        assert server.returncode==0,server.returncode
