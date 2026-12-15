#!/usr/bin/env python3
"""Link the native ImGui regression with exactly the application build's objects."""
import argparse
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument("build", type=Path, help="CMake Ninja build with CMAKE_EXPORT_COMPILE_COMMANDS=ON")
args = p.parse_args()
build = args.build.resolve()
source = Path(__file__).resolve().parent / "d1_local_regression.cpp"
cc = next(e for e in json.loads((build / "compile_commands.json").read_text())
          if e["file"].endswith("/src/casioemu.cpp"))
compiler = shlex.split(cc["command"])
compiler[compiler.index("-o") + 1] = str(build / "d1_local_regression.o")
i = compiler.index("-c") + 1
compiler[i] = str(source)
subprocess.run(compiler, cwd=cc["directory"], check=True)
link = None
for line in subprocess.check_output(["ninja", "-C", str(build), "-t", "commands", "CasioEmuMsvc"], text=True).splitlines():
    if "src/casioemu.cpp.o" in line and "-o CasioEmuMsvc/CasioEmuMsvc" in line and " && " in line:
        link = shlex.split(line.split(" && ")[1])
if not link:
    raise SystemExit("Cannot identify the native executable link command")
link = [a for a in link if a != "-Xlinker" and not a.startswith("--dependency-file=")]
link = [str(build / "d1_local_regression.o") if a.endswith("/src/casioemu.cpp.o") else a for a in link]
target = build / "d1_local_regression"
link[link.index("-o") + 1] = str(target)
if subprocess.run(link,cwd=build).returncode:
    raise SystemExit("Could not link the D1 local regression")

with tempfile.TemporaryDirectory(prefix="d1-synthetic-",dir=build) as tmp:
    root = Path(tmp)
    model = root / "cw2"
    model.mkdir()
    if (build/"CasioEmuMsvc"/"locales").is_dir():
        (root/"locales").symlink_to(build/"CasioEmuMsvc"/"locales",target_is_directory=True)
    def rect(x,y,w,h):
        return dict(x=x,y=y,w=w,h=h)
    def sprite(r):
        return dict(src=r,dest=r)
    config = dict(model_name="Synthetic CWII D1",hardware_id=5,csr_mask=15,real_hardware=True,
                  pd_value=0,interface_path="face.svg",rom_path="fixture.bin",flash_path="",
                  ink_color=dict(r=0,g=0,b=0),enable_new_screen=True,is_sample_rom=False,
                  legacy_ko=False,u16_mode=True,large_model=True,ml620_mirroring=False,
                  screen_width=192,screen_height=64,screen_scale_y=1.0,
                  buttons=[dict(rect=rect(4,76,20,16),kiko=17,keyname="1")],
                  sprites=dict(rsd_interface=sprite(rect(0,0,200,100)),
                               rsd_pixel=sprite(rect(0,0,1,1))))
    (model/"config.json").write_text(json.dumps(config),encoding="utf-8")
    image=bytearray(struct.pack("<H",0xfe8f)*(0x80000//2))
    struct.pack_into("<HH",image,0,0x9ffe,0x100)
    (model/"fixture.bin").write_bytes(image)
    (model/"face.svg").write_text('<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100"><rect width="200" height="100" fill="white"/></svg>',encoding="utf-8")
    env={**os.environ,"SDL_VIDEODRIVER":"offscreen","SDL_AUDIODRIVER":"dummy","HOME":str(root),
         "XDG_CACHE_HOME":str(root),"XDG_CONFIG_HOME":str(root),"XDG_DATA_HOME":str(root)}
    for key in ("WAYLAND_DISPLAY","DISPLAY","SENTRY_DSN"):
        env.pop(key,None)
    subprocess.run([str(target),str(model)],env=env,cwd=root,check=True,timeout=20)
