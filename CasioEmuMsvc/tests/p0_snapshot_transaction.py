#!/usr/bin/env python3
"""P0 snapshot I/O fault regression on disposable models using the native WS API."""
import argparse
import http.client
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time

from native_server_smoke import make_models

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('exe',type=Path)
p.add_argument('--fixtures',type=Path,help='private validated model directory; omitted generates one benign synthetic fixture')
p.add_argument('--model',action='append',default=[],help='exact selected fixture folder; repeat for multiple families')
p.add_argument('--baseline',action='store_true',help='demonstrate the expected original bug, not acceptance')
p.add_argument('--browser',choices=('before','after'),help='actual Chromium snapshot acceptance (requires Playwright)')
p.add_argument('--chromium',type=Path,help='optional Chromium binary; otherwise CHROMIUM or Playwright default')
p.add_argument('--lcd-only',action='store_true',help='run just real LCD/key smoke on cold model copies')
p.add_argument('--lcd-input',action='store_true',help='also run existing real LCD/key smoke against the copied models')
args=p.parse_args()
source=Path(__file__).resolve().parent
repo=source.parents[1]
exe=args.exe.resolve(strict=True)
assert (repo/'frontend'/'dist'/'index.html').is_file()
assert bool(args.fixtures)==bool(args.model),'select only explicit copies from the private directory'
with tempfile.TemporaryDirectory(prefix='casioemu-p0-snap-') as tmp:
    root=Path(tmp)
    models=root/'models'
    if args.fixtures:
        models.mkdir()
        for name in args.model:
            assert name==Path(name).name and name not in ('.','..')
            original=args.fixtures/name
            assert original.is_dir() and not original.is_symlink()
            target=models/name
            target.mkdir()
            for f in original.iterdir():
                if f.name=='config.bin': continue  # generated under this temporary session only
                assert f.is_file() and not f.is_symlink() and f.suffix in {'.bin','.svg','.png','.json','.bmp'}
                shutil.copyfile(f,target/f.name)
    else:
        make_models(models)
        shutil.rmtree(models/'fixture-svg')
        shutil.rmtree(models/'fixture-5800p')
    shim=root/'snapshot-fault.so'
    subprocess.run(['cc','-std=c11','-shared','-fPIC','-O2','-Wall','-Wextra',
                    str(source/'snapshot_fault_shim.c'),'-ldl','-o',str(shim)],check=True)
    with socket.socket() as sock:
        sock.bind(('127.0.0.1',0))
        port=sock.getsockname()[1]
    url=f'http://127.0.0.1:{port}'
    env={**os.environ,'HOME':tmp,'XDG_CACHE_HOME':tmp,'XDG_CONFIG_HOME':tmp,'XDG_DATA_HOME':tmp,
         'NO_PROXY':'127.0.0.1,localhost','no_proxy':'127.0.0.1,localhost','EMU_URL':url,
         'SDL_VIDEODRIVER':'not_a_video_driver','SDL_AUDIODRIVER':'not_an_audio_driver',
         'CASIOEMU_TEST_MODEL_DIR':str(models),'CASIOEMU_TEST_SNAPSHOT_FAULT':str(root/'fault'),
         'CASIOEMU_TEST_SNAPSHOT_TRACE':str(root/'fault-trace'),
         'CASIOEMU_TEST_SNAPSHOT_BASELINE':str(int(args.baseline))}
    for key in ('DISPLAY','WAYLAND_DISPLAY','XDG_RUNTIME_DIR','SENTRY_DSN','LD_PRELOAD'):
        env.pop(key,None)
    cmd=[str(exe),'headless=1',f'port={port}',f'models={models}',f'webroot={repo/"frontend"/"dist"}']
    with (root/'server.log').open('w+') as log:
        server=subprocess.Popen(cmd,env=dict(env,LD_PRELOAD=str(shim)),cwd=root,stdout=log,stderr=subprocess.STDOUT)
        try:
            for attempt in range(350):
                if server.poll() is not None: raise RuntimeError('server stopped unexpectedly')
                conn=http.client.HTTPConnection('127.0.0.1',port,timeout=.8)
                try:
                    conn.request('GET','/api/local/models')
                    response=conn.getresponse()
                    assert response.status==200
                    catalogue=json.loads(response.read())['models']
                    break
                except (ConnectionRefusedError,TimeoutError):
                    time.sleep(.1)
                finally:
                    conn.close()
            else: raise RuntimeError('isolated service did not start')
            expected=set(args.model or ['fixture-cwii'])
            assert {m['folder'] for m in catalogue}==expected, [m['folder'] for m in catalogue]
            if args.browser:
                browser_env={**env,'CASIOEMU_TEST_SNAPSHOT_BROWSER':args.browser}
                if args.chromium:
                    browser_env['CHROMIUM']=str(args.chromium.resolve(strict=True))
                subprocess.run(['node',str(repo/'frontend'/'test'/'p0-snapshot-browser.mjs')],env=browser_env,cwd=repo,check=True,timeout=80)
            elif not args.lcd_only:
                subprocess.run(['node',str(repo/'frontend'/'test'/'p0-snapshot-transaction.mjs')],env=env,cwd=repo,check=True,timeout=240)
            if args.lcd_input or args.lcd_only:
                subprocess.run(['node',str(repo/'frontend'/'test'/'smoke.mjs'),*sorted(expected)],env=env,cwd=repo,check=True,timeout=120)
        except BaseException:
            log.seek(0)
            print(log.read()[-5000:])
            raise
        finally:
            if server.poll() is None: server.terminate()
            try: server.wait(10)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
                raise
            assert server.returncode==0,server.returncode
