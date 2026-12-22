"""Verify actual native SDK debugger operations without a commercial ROM."""
from pathlib import Path
import argparse,json,os,socket,struct,subprocess,tempfile,time,urllib.request
from native_server_smoke import make_models
repo=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser(description="Exercise D1 over the real local SDK using a generated benign NOP/call/return program.")
parser.add_argument("executable",type=Path)
parser.add_argument("--webroot",type=Path)
parser.add_argument("--points-browser",action="store_true",help="Run targeted UI clear regression (requires Playwright, optional CHROMIUM environment variable)")
parser.add_argument("--combined",action="store_true",help="Use headless=1 for the combined desktop/server executable")
args=parser.parse_args()
exe=args.executable.resolve()
with tempfile.TemporaryDirectory(prefix='cd1-debug-sdk-') as tmp:
    d=Path(tmp)
    model=d/'models'
    make_models(model)
    for folder in model.iterdir():
        rom=bytearray(struct.pack("<H",0xfe8f)*(0x80000//2))
        struct.pack_into("<HH",rom,0,0x9ffe,0x100)
        struct.pack_into("<HHHH",rom,0x100,0xf001,0x110,0xf000,0x100)
        struct.pack_into("<H",rom,0x110,0xfe1f)
        if args.points_browser:
            # Three normal nX guest accesses: read A, store A, read B.
            struct.pack_into("<6H",rom,0x120,0x9010,0x9010,0x9011,0x9010,0x9010,0x9011)
        (folder/"zero.bin").write_bytes(rom)
    with socket.socket() as s:
        s.bind(('127.0.0.1',0))
        port=s.getsockname()[1]
    url=f'http://127.0.0.1:{port}'
    env=dict(os.environ,HOME=str(d),XDG_CACHE_HOME=str(d),XDG_CONFIG_HOME=str(d),XDG_DATA_HOME=str(d),
             SDL_VIDEODRIVER='not_a_video_driver',SDL_AUDIODRIVER='not_an_audio_driver',
             NO_PROXY='127.0.0.1,localhost',no_proxy='127.0.0.1,localhost',EMU_URL=url)
    for k in ('SENTRY_DSN','DISPLAY','WAYLAND_DISPLAY','XDG_RUNTIME_DIR'):env.pop(k,None)
    with (d/'server.log').open('w+') as log:
        command=[str(exe),f'port={port}',f'models={model}']
        if args.webroot:command.append(f'webroot={args.webroot.resolve()}')
        if args.combined:command.append("headless=1")
        srv=subprocess.Popen(command,
                             env=env,cwd=d,stdout=log,stderr=subprocess.STDOUT)
        try:
            for _ in range(100):
                if srv.poll() is not None:raise RuntimeError('native server exited')
                try:
                    models=json.load(urllib.request.urlopen(url+'/api/local/models',timeout=1))['models']
                    break
                except OSError:time.sleep(.05)
            else:raise RuntimeError('native server did not advertise catalog')
            assert {m['folder'] for m in models}=={'fixture-cwii','fixture-svg','fixture-5800p'},models
            failures=[]
            for file in (('points-clear-ui.mjs',) if args.points_browser else ('d1-candidate.mjs',)):
                r=subprocess.run(['node',str(repo/'frontend/test'/file)],cwd=repo,env=env,timeout=30,text=True)
                print(f'{file}: exit {r.returncode}',flush=True)
                if r.returncode:failures.append(file)
            assert not failures,failures
        finally:
            if srv.poll() is None:srv.terminate()
            try:srv.wait(10)
            except subprocess.TimeoutExpired:srv.kill();srv.wait()
            if srv.returncode!=0:
                log.seek(0)
                print(log.read()[-2000:])
                raise AssertionError(srv.returncode)
