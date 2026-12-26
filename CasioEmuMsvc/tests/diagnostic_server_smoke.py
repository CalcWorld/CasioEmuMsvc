"""Real native HTTP + worker logs, using synthetic models and isolated profiles.

Pass a desktop+server or pure native server executable. Use a loopback-only test
environment; no private or online models are needed. On Windows run from
an attached console so the owned child process group can receive Ctrl+Break.
"""
import argparse
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import sys
import time
import urllib.request
import urllib.error

from native_server_smoke import make_models


def request(url, method="GET", data=None, status=200):
    req=urllib.request.Request(url,data=data,method=method,
        headers={"Origin":"https://example.invalid","X-Forwarded-Proto":"https"})
    try:
        with urllib.request.urlopen(req,timeout=15) as response:
            assert response.status==status, (url,response.status)
            return response.read(),response.headers
    except urllib.error.HTTPError as exc:
        assert exc.code==status, (url,exc.code,exc.read())


def wait(check,timeout=12):
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        if check():return
        time.sleep(.05)
    raise AssertionError("Timed out waiting for native state")


class Server:
    def __init__(self,exe,root,models,webroot,host_file,server_only):
        with socket.socket() as pick:
            pick.bind(("127.0.0.1",0))
            self.port=pick.getsockname()[1]
        self.base=f"http://127.0.0.1:{self.port}"
        self.output=root/f"terminal-{self.port}.txt"
        prior=set((root/"logs").glob("session-*"))
        env={**os.environ,"HOME":str(root/"home"),"XDG_STATE_HOME":str(root/"state"),
             "LOCALAPPDATA":str(root/"local"),"NO_PROXY":"127.0.0.1,localhost",
             "no_proxy":"127.0.0.1,localhost"}
        cmd=[str(exe),f"port={self.port}",f"models={models}","model_transfer=0"]
        if not server_only:cmd.append("headless=1")
        if host_file:cmd.append("log_file=1")
        if webroot is not None:cmd.append(f"webroot={webroot}")
        self.log=self.output.open("wb")
        flags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name=="nt" else 0
        self.process=subprocess.Popen(cmd,cwd=root,env=env,stdout=self.log,stderr=subprocess.STDOUT,
                                      creationflags=flags)
        def live():
            if self.process.poll() is not None:
                raise RuntimeError(f"Native process exited {self.process.returncode}")
            try: return request(self.base+"/api/local/models")[0]
            except OSError:return False
        try:
            wait(live)
            added=set((root/"logs").glob("session-*"))-prior
            assert len(added)==1,added
            self.session=added.pop()
            assert (self.session/"host.log").exists()==host_file
        except BaseException:
            self.stop()
            raise

    def get(self,path):
        return json.loads(request(self.base+path)[0])

    def launch(self):
        model=next(m for m in self.get("/api/local/models")["models"] if m["folder"]=="fixture-cwii")
        request(self.base+"/api/local/launch","POST",model["id"].encode(),204)
        return model["id"]

    def export(self,path="/api/settings/logs/export"):
        body,headers=request(self.base+path)
        assert headers["Content-Type"].startswith("text/plain")
        assert "CasioEmu-diagnostics.txt" in headers["Content-Disposition"]
        assert headers["Cache-Control"]=="no-store"
        assert len(body)<=8*1024*1024
        return body.decode()

    def stop(self):
        if self.process.poll() is None:
            self.process.send_signal(signal.CTRL_BREAK_EVENT if os.name=="nt" else signal.SIGINT)
            try:self.process.wait(15)
            except subprocess.TimeoutExpired:
                self.process.kill();self.process.wait()
                raise
        self.log.close()
        assert self.process.returncode==0,(self.process.returncode,self.output.read_text(errors="replace")[-2000:])


def verify(exe,webroot,server_only):
    with tempfile.TemporaryDirectory(prefix="casioemu-diagnostic-server-") as temporary:
        root=Path(temporary)
        # Distinct synthetic model directories, shared diagnostics root.
        a_models=root/"models-a";b_models=root/"models-b"
        make_models(a_models);make_models(b_models)
        running=[]
        def start(models,file):
            server=Server(exe,root,models,webroot,file,server_only)
            running.append(server)
            return server
        try:
            a=start(a_models,False)
            b=start(b_models,True)
            assert a.session!=b.session
            assert not (a.session/"host.log").exists()
            assert (b.session/"host.log").exists()
            if os.name=="nt" or sys.platform.startswith("linux"):
                # The actual host waiter observes this synthetic worker's
                # abnormal exit. No later startup is needed to tag it.
                other=b.launch()
                def worker_log():
                    return list(b.session.glob(f"worker-{other}-*.log"))
                wait(worker_log)
                wait(lambda:"Model initialized" in worker_log()[0].read_text())
                worker_pid=int(worker_log()[0].stem.split("-")[2])
                if sys.platform.startswith("linux"):
                    fdpaths=[]
                    for fd in Path(f"/proc/{worker_pid}/fd").iterdir():
                        try:fdpaths.append(os.readlink(fd))
                        except OSError:pass
                    assert not any(str(b.session/"host.log") in path for path in fdpaths),fdpaths
                if os.name=="nt":
                    os.kill(worker_pid,42)
                    reason="exited with code 42"
                else:
                    os.kill(worker_pid,signal.SIGKILL)
                    reason=f"terminated by signal {signal.SIGKILL.value}"
                wait(lambda:f"Instance {other} PID {worker_pid} {reason}" in (b.session/"host.log").read_text())
                wait(lambda:list(b.session.glob(f"worker-{other}-*.completed")))
                print("PASS host logged abnormal worker exit and marked worker completed")
            instance=a.launch()
            worker=lambda: list(a.session.glob(f"worker-{instance}-*.log"))
            wait(worker)
            wait(lambda:"Model initialized" in worker()[0].read_text())
            # The real worker writes regardless of the headless host file switch.
            text=a.export()
            assert "Worker started" in text and "Model initialized" in text
            assert f"port {b.port}" not in text
            (a.session/"config.json").write_text("TEST_PRIVATE_CONFIG_EXCLUDE")
            (a.session/"password.txt").write_text("TEST_PRIVATE_PASSWORD_EXCLUDE")
            text=a.export("/api/settings/logs/export?path=password.txt")
            assert "TEST_PRIVATE_" not in text
            request(a.base+"/api/desktop/logs/open","POST",b"",404)
            body,_=request(a.base+"/api/settings/logs/export","HEAD")
            assert not body
            # Restart actual workers repeatedly; never delete the live one.
            for _ in range(4):
                request(a.base+f"/api/instances/{instance}/restart","POST",b"",204)
            wait(lambda:len(list(a.session.glob("worker-*.active")))==4)
            request(a.base+f"/api/instances/{instance}","DELETE",status=204)
            wait(lambda:len(list(a.session.glob("worker-*.active")))==3)
            assert any("Process shutting down" in p.read_text() for p in a.session.glob("worker-*.log"))
            b.stop()
            assert f"port {b.port}" in a.export(),"closed host may be included"
            # Restarting the HTTP transport stays in the same host session.
            old=a.get("/api/service")["generation"]
            request(a.base+"/api/service/restart","POST",b"",202)
            def restarted():
                try:return a.get("/api/service")["generation"]!=old
                except OSError:return False
            wait(restarted)
            assert a.session.exists()
            a.stop()
            assert "Process shutting down" in a.output.read_text(errors="replace")
            assert "Process shutting down" in (b.session/"host.log").read_text()
            assert len(list((root/"logs").glob("session-*")))==2
            print("PASS real HTTP anonymous export, independent worker logs, active host isolation, native restart and graceful stop")
        finally:
            for server in reversed(running):
                if server.process.poll() is None:server.stop()


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable",type=Path)
    parser.add_argument("--webroot",type=Path)
    parser.add_argument("--server-only",action="store_true")
    args=parser.parse_args()
    verify(args.executable.resolve(),args.webroot and args.webroot.resolve(),args.server_only)
