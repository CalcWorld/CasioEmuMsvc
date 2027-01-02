#!/usr/bin/env python3
"""Test large negotiated native management uploads through the actual Bridge.

Supply a desktop_ipc_harness linked to the tested pure-server build and the
corresponding worker executable. Uses only generated ROM/Flash/artwork and a
synthetic password. This is a native Bridge test, not Android WebView runtime.
"""
import argparse
import base64
import json
import os
from pathlib import Path
import subprocess
import shutil
import tempfile
from native_server_smoke import make_models

def b64(data):
    return base64.b64encode(data).decode("ascii")

def fresh_model_folder(harness, worker, webroot):
    with tempfile.TemporaryDirectory(prefix="native-folder-empty-") as directory:
        work=Path(directory)
        fixtures=work/"fixtures"
        make_models(fixtures)
        picked=work/"picked-model"
        shutil.copytree(fixtures/"fixture-cwii",picked)
        (picked/"nested").mkdir()
        (picked/"nested"/"note.txt").write_bytes(b"synthetic")
        models=work/"custom"/"models"
        assert not models.parent.exists()
        env={**os.environ,"HOME":str(work),"LOCALAPPDATA":str(work),"XDG_CACHE_HOME":str(work),
             "XDG_CONFIG_HOME":str(work),"XDG_DATA_HOME":str(work)}
        for key in ("SENTRY_DSN","DISPLAY","WAYLAND_DISPLAY"):
            env.pop(key,None)
        with (work/"host.log").open("w+") as log:
            p=subprocess.Popen([str(harness),str(worker),str(models),str(webroot),str(work)],cwd=work,env=env,
                               stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=log,text=True)
            try:
                assert json.loads(p.stdout.readline())["ready"]
                assert models.is_dir() and not list(models.iterdir())
                models.rmdir()
                p.stdin.write(json.dumps({"window":"main","message":json.dumps({"type":"file-folder","id":1})})+"\n")
                p.stdin.flush()
                while True:
                    message=json.loads(p.stdout.readline())["message"]
                    if message["type"]=="reply":
                        assert message["id"]==1 and message["status"]==201,message
                        break
                    assert message["type"] in ("picking","processing"),message
                for file in picked.rglob("*"):
                    if file.is_file():
                        assert (models/"picked-model"/file.relative_to(picked)).read_bytes()==file.read_bytes()
            finally:
                p.stdin.close()
                try:p.wait(15)
                except subprocess.TimeoutExpired:p.kill();p.wait()
            assert p.returncode==0,p.returncode
    print("PASS native startup creates models directory and file-folder picker recovers it after removal")

def run(harness, worker, webroot):
    with tempfile.TemporaryDirectory(prefix="native-package-ipc-") as directory:
        work=Path(directory)
        models=work/"models"
        make_models(models)
        # A real portable large SVG-backed raster fixture; padding in its
        # comment is benign, not a real calculator asset or firmware.
        panel=models/"fixture-cwii"/"face.svg"
        panel.write_bytes(panel.read_bytes().replace(b"</svg>",b"<!--"+b"x"*(8*1024*1024)+b"--></svg>"))
        env={**os.environ,"HOME":str(work),"LOCALAPPDATA":str(work),"XDG_CACHE_HOME":str(work),"XDG_CONFIG_HOME":str(work),"XDG_DATA_HOME":str(work)}
        for key in ("SENTRY_DSN","DISPLAY","WAYLAND_DISPLAY"):
            env.pop(key,None)
        with (work/"host.log").open("w+") as log:
            p=subprocess.Popen([str(harness),str(worker),str(models),str(webroot),str(work)],cwd=work,env=env,
                               stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=log,text=True)
            try:
                assert json.loads(p.stdout.readline())["ready"]
                identifier=0
                def send(message):
                    p.stdin.write(json.dumps({"window":"main","message":json.dumps(message,separators=(",",":"))})+"\n")
                    p.stdin.flush()
                def receive():
                    value=json.loads(p.stdout.readline())
                    assert "error" not in value,value
                    return value["message"]
                def request(path,method="GET",body=b"",headers=None,large=False):
                    nonlocal identifier
                    identifier+=1
                    i=identifier
                    send({"type":"request","id":i,"method":method,"path":path,"length":len(body),
                          "headers":{k:b64(v) for k,v in (headers or {}).items()},"largeUpload":large})
                    chunks=0
                    message=receive()
                    if body:
                        chunk_size=192*1024 if large else 48*1024
                        assert message["type"]=="ack" and message["chunkSize"]==chunk_size,message
                        for offset in range(0,len(body),chunk_size):
                            send({"type":"upload","id":i,"payload":b64(body[offset:offset+chunk_size])})
                            chunks+=1
                            message=receive()
                            if offset+chunk_size<len(body):
                                assert message["type"]=="ack",message
                    return response(i,message,chunks)
                def file_operation(action,**fields):
                    nonlocal identifier
                    identifier+=1
                    send(dict(type=action,id=identifier,**fields))
                    msg=receive()
                    while msg["type"] in ("picking","processing"):
                        msg=receive()
                    return response(identifier,msg,0)[:2]
                def response(i,message,chunks):
                    assert message["type"]=="reply" and message["id"]==i,message
                    status=message["status"]
                    result=bytearray()
                    while len(result)<message["length"]:
                        send({"type":"pull","id":i})
                        part=receive()
                        assert part["type"]=="chunk"
                        result.extend(base64.b64decode(part["payload"],validate=True))
                    assert len(result)==message["length"]
                    return status,bytes(result),chunks
                picked=work/"picked-model"
                shutil.copytree(models/"fixture-5800p",picked)
                (picked/"nested").mkdir()
                (picked/"nested"/"note.txt").write_bytes(b"test")
                assert file_operation("file-folder")[0]==201
                assert (models/"picked-model"/"nested"/"note.txt").read_bytes()==b"test"
                assert (models/"picked-model"/"zero.bin").read_bytes()==(picked/"zero.bin").read_bytes()
                watched=work/"watched.txt"
                watched.write_bytes(b"first")
                code,metadata=file_operation("file-text")
                assert code==200
                token=json.loads(metadata)["token"]
                assert file_operation("file-read",token="bogus")[0]==404
                assert file_operation("file-read",token=token)==(200,b"first")
                assert file_operation("file-read",token=token)[0]==204
                assert file_operation("file-remember",token="bogus",enabled=True)[0]==404
                assert file_operation("file-remember",token=token,enabled=True)[0]==204
                assert file_operation("file-release",token=token)[0]==204
                code,saved=file_operation("file-text",restore=True)
                assert code==200 and json.loads(saved)["name"]=="watched.txt"
                token=json.loads(saved)["token"]
                assert file_operation("file-read",token=token)==(200,b"first")
                assert file_operation("file-remember",token=token,enabled=False)[0]==204
                assert file_operation("file-text",restore=True)[0]==204
                watched.unlink()
                assert file_operation("file-read",token=token)[0]==422
                watched.write_bytes(b"other")
                assert file_operation("file-read",token=token)==(200,b"other")
                assert file_operation("file-read",token=token,force=True)==(200,b"other")
                watched.write_bytes(b"x"*(256*1024+1))
                assert file_operation("file-read",token=token)[0]==413
                assert file_operation("file-release",token=token)[0]==204
                assert file_operation("file-read",token=token)[0]==404
                print("PASS folder import, bounded read-only text, replacement and release")
                code,body,_=request("/api/local/models")
                assert code==200
                catalog=json.loads(body)["models"]
                model=next(m for m in catalog if m["folder"]=="fixture-cwii")
                password=b"synthetic-test-only"
                code,package,_=request("/api/local/export/"+model["id"],"POST",headers={"x-casioemu-package-password":password})
                assert code==200 and 8*1024*1024<len(package)<16*1024*1024
                original={p.name for p in models.iterdir()}
                headers={"x-casioemu-package-name":b"ipc-large","content-type":b"application/octet-stream"}
                code,error,chunks=request("/api/local/import","POST",package,headers,True)
                assert code==422 and json.loads(error)["error"]=="password-required"
                assert {p.name for p in models.iterdir()}==original
                assert chunks==(len(package)+192*1024-1)//(192*1024)
                code,error,chunks2=request("/api/local/import","POST",package,{**headers,"x-casioemu-package-password":password},True)
                assert code==201 and chunks2==chunks,code
                assert (models/"ipc-large"/"face.svg").read_bytes()==panel.read_bytes()
                assert (models/"ipc-large"/"zero.bin").read_bytes()==(models/"fixture-cwii"/"zero.bin").read_bytes()
                code,error,legacy=request("/api/local/import","POST",package,{**headers,"x-casioemu-package-name":b"ipc-legacy","x-casioemu-package-password":password},False)
                assert code==201 and legacy==(len(package)+48*1024-1)//(48*1024),code
                assert (models/"ipc-legacy"/"face.svg").read_bytes()==panel.read_bytes()
                print(f"PASS real native package transfer: {len(package)} bytes, {chunks} mobile / {legacy} standard chunks; encrypted prompt/no write and both exact imports")
            finally:
                if p.stdin:p.stdin.close()
                try:p.wait(15)
                except subprocess.TimeoutExpired:p.kill();p.wait()
            assert p.returncode==0,p.returncode

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("harness",type=Path)
    parser.add_argument("worker",type=Path)
    parser.add_argument("webroot",type=Path)
    args=parser.parse_args()
    fresh_model_folder(args.harness.resolve(),args.worker.resolve(),args.webroot.resolve())
    run(args.harness.resolve(),args.worker.resolve(),args.webroot.resolve())
