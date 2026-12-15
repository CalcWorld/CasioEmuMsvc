#!/usr/bin/env python3
"""Link the real desktop Code view, and hover a benign ePS NOP in SDL offscreen mode."""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument("build", type=Path, help="desktop CMake Ninja build with CMAKE_EXPORT_COMPILE_COMMANDS=ON")
p.add_argument("--model", type=Path, help="optional ePS model; copied before use")
args = p.parse_args()
build = args.build.resolve()
source = Path(__file__).with_suffix(".cpp").resolve()
cc = next(e for e in json.loads((build / "compile_commands.json").read_text())
          if e["file"].endswith("/src/casioemu.cpp"))

with tempfile.TemporaryDirectory(prefix="eps-code-help-") as tmp:
    root = Path(tmp)
    obj = root / "test.o"
    target = root / "eps_code_help_regression"
    compiler = shlex.split(cc["command"])
    compiler[compiler.index("-o") + 1] = str(obj)
    compiler[compiler.index("-c") + 1] = str(source)
    subprocess.run(compiler, cwd=cc["directory"], check=True)
    link = None
    for line in subprocess.check_output(["ninja","-C",str(build),"-t","commands","CasioEmuMsvc"],text=True).splitlines():
        if "src/casioemu.cpp.o" in line and "-o CasioEmuMsvc/CasioEmuMsvc" in line and " && " in line:
            link = shlex.split(line.split(" && ")[1])
    if not link:
        raise SystemExit("Cannot identify native executable link command")
    link = [a for a in link if a != "-Xlinker" and not a.startswith("--dependency-file=")]
    link = [str(obj) if a.endswith("/src/casioemu.cpp.o") else a for a in link]
    link[link.index("-o") + 1] = str(target)
    subprocess.run(link,cwd=build,check=True)

    locales = root / "locales"
    locales.mkdir()
    shutil.copyfile(source.parents[1] / "locales" / "en_US.lc",locales / "en_US.lc")
    model = root / "eps"
    if args.model:
        shutil.copytree(args.model,model)
    else:
        model.mkdir()
        def sprite(x,y,w,h):
            r = dict(x=x,y=y,w=w,h=h)
            return dict(src=r,dest=r)
        config = dict(model_name="Synthetic ePS Code Help",hardware_id=10,csr_mask=15,
                      real_hardware=True,pd_value=0,interface_path="face.svg",rom_path="fixture.bin",
                      flash_path="",ink_color=dict(r=0,g=0,b=0),enable_new_screen=True,
                      is_sample_rom=False,legacy_ko=False,u16_mode=False,large_model=False,
                      ml620_mirroring=False,screen_width=96,screen_height=31,screen_scale_y=1.0,
                      buttons=[dict(rect=dict(x=4,y=76,w=20,h=16),kiko=17,keyname="1")],
                      sprites=dict(rsd_interface=sprite(0,0,200,100),rsd_pixel=sprite(0,0,1,1)))
        (model/"config.json").write_text(json.dumps(config),encoding="utf-8")
        (model/"fixture.bin").write_bytes(bytes(65536))  # packed ePS NOP words
        (model/"face.svg").write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100">'
            '<rect width="200" height="100" fill="white"/></svg>',encoding="utf-8")
    env=dict(os.environ,SDL_VIDEODRIVER="offscreen",SDL_AUDIODRIVER="dummy",HOME=str(root),
             XDG_CACHE_HOME=str(root),XDG_CONFIG_HOME=str(root),XDG_DATA_HOME=str(root))
    for name in ("DISPLAY","WAYLAND_DISPLAY","SENTRY_DSN"):
        env.pop(name,None)
    subprocess.run([str(target),str(model)],env=env,cwd=root,check=True,timeout=30)
