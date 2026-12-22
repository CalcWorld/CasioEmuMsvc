"""Exercise installed MCP in a dedicated, synthetic pure-server run.

Pass an executable with MCP installed next to it, and optionally a local
webroot. The test supplies no real firmware, credentials or external traffic.
"""
import argparse
import json
import socket
import subprocess
import tempfile
import time
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, build_opener, ProxyHandler

from native_server_smoke import make_models

http = build_opener(ProxyHandler({}))


def request(base, path, method="GET", body=None):
    if isinstance(body, dict):
        body = json.dumps(body).encode()
    try:
        with http.open(Request(base + path, data=body, method=method), timeout=4) as reply:
            data = reply.read()
            return reply.status, json.loads(data) if data else None
    except HTTPError as error:
        return error.code, None


def reserve():
    server = socket.socket()
    server.bind(("127.0.0.1", 0))
    server.listen()
    return server


def run(executable, webroot):
    with tempfile.TemporaryDirectory(prefix="casio-plugin-listener-") as tmp:
        root = Path(tmp)
        make_models(root / "models")
        config = root / "config/plugins/MCP.json"
        config.parent.mkdir(parents=True)
        # Legacy deployment contains no listener setting.
        config.write_text('{"enabled":true,"settings":{"readOnly":true}}')
        with reserve() as occupied, reserve() as available, reserve() as service:
            old_port = service.getsockname()[1]
            new_port = available.getsockname()[1]
            busy_port = occupied.getsockname()[1]
            main = f"http://127.0.0.1:{old_port}"
            separate = f"http://127.0.0.1:{new_port}"
            service.close()
            available.close()
            argv = [executable, "headless=1", f"port={old_port}"]
            if webroot:
                argv.append(f"webroot={webroot}")
            process = subprocess.Popen(argv, cwd=root)
            try:
                for _ in range(100):
                    try:
                        status, listing = request(main, "/api/local/models")
                        if status == 200:
                            break
                    except OSError:
                        time.sleep(0.05)
                else:
                    raise AssertionError("Server did not start")
                id = listing["models"][0]["id"]
                def tools(base):
                    status, reply = request(base, "/mcp", "POST", {
                        "jsonrpc": "2.0", "id": 1, "method": "tools/list"
                    })
                    assert status == 200 and isinstance(reply["result"]["tools"], list), (status, reply)
                    return {tool["name"] for tool in reply["result"]["tools"]}
                assert "pause" not in tools(main)
                assert request(main, "/api/local/launch","POST",id.encode())[0] == 204
                generation = request(main, "/api/service")[1]
                plugin = "/api/plugins/MCP"

                def configure(port, enabled=True):
                    assert request(main,plugin,"PUT",{
                        "enabled": enabled,"settings":{"readOnly":True,"listenPort":port}
                    })[0] == 204
                    return request(main,plugin+"/restart","POST")[0]

                assert configure(new_port) == 204
                assert request(main,"/mcp")[0] == 404
                assert "pause" not in tools(separate)
                assert request(separate,"/api/local/models")[0] == 404
                assert request(separate,"/ws")[0] == 404
                assert configure(busy_port) == 503
                assert request(main,"/mcp")[0] == 404
                status, installed = request(main,"/api/plugins")
                assert status == 200
                item = next(p for p in installed if p["id"] == "MCP")
                assert "listen" in item["failure"].lower() and not item["running"]
                with socket.socket() as check:
                    check.settimeout(1)
                    assert check.connect_ex(("127.0.0.1",new_port)) != 0, "Previous listener survived plugin reload"
                assert configure(0) == 204 and "pause" not in tools(main)
                assert configure(0,False) == 204 and request(main,"/mcp")[0] == 404
                assert request(main,"/api/service")[1] == generation
                _, current = request(main,"/api/instances")
                assert any(i["id"]==id and i["state"]=="running" for i in current["instances"]),current
                assert request(main,"/api/instances/"+id,"DELETE")[0] == 204
                print("PASS existing /mcp, independent listen/stop, read-only, port conflict, worker retained")
            finally:
                process.terminate()
                process.wait(timeout=15)
                assert process.returncode == 0


def callback_test(harness):
    from urllib.parse import urlsplit
    for complete in (True, False):
        proc = subprocess.Popen([harness,"callback"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)
        try:
            address = urlsplit(proc.stdout.readline().strip())
            assert address.scheme=="http" and address.hostname=="127.0.0.1" and address.port
            assert address.path.startswith("/casioemu-auth-")
            if complete:
                assert request(f"http://{address.netloc}",address.path+"?approval_grant=fixture-grant")[0]==204
            proc.stdin.write("grant\n" if complete else "cancel\n")
            proc.stdin.flush()
            assert proc.stdout.readline().strip()=="closed"
            assert proc.wait(timeout=5)==0
            with socket.socket() as probe:
                probe.settimeout(1)
                assert probe.connect_ex(("127.0.0.1",address.port))!=0
        finally:
            if proc.poll() is None: proc.terminate()
            proc.wait(timeout=5)
    print("PASS temporary callback accepts one grant and releases port on completion/cancel")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--webroot", type=Path)
    parser.add_argument("--ipc-harness", type=Path)
    args = parser.parse_args()
    run(args.executable.resolve(), args.webroot and args.webroot.resolve())
    if args.ipc_harness: callback_test(args.ipc_harness.resolve())
