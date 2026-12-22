"""Run a real release-mode app/ImGui loop with synthetic data on offscreen SDL.

Supply the configured Linux Ninja desktop build directory. This uses GNU
ld's --wrap solely to observe actual SDL_RenderPresent calls without adding
test code to the distributed emulator. The original executable is unchanged.
"""
import argparse
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from native_server_smoke import make_models


def smoke(build):
    build = Path(build).resolve()
    here = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory(prefix="casioemu-imgui-smoke-") as tmp:
        tmp = Path(tmp)
        models = tmp / "models"
        make_models(models)
        compile_db = json.loads((build / "compile_commands.json").read_text())
        record = next(r for r in compile_db if r["file"].endswith("/src/casioemu.cpp"))
        cmd = shlex.split(record["command"])
        probe = tmp / "probe.o"
        cmd[cmd.index("-o") + 1] = str(probe)
        cmd[cmd.index("-c") + 1] = str(here / "desktop_render_probe.cpp")
        subprocess.run(cmd, cwd=record["directory"], check=True)
        lines = subprocess.check_output(["ninja", "-t", "commands", "CasioEmuMsvc"], cwd=build, text=True).splitlines()
        line = next(line for line in reversed(lines) if " -o CasioEmuMsvc/CasioEmuMsvc " in line)
        linker = shlex.split(line)
        output = tmp / "desktop-probe"
        # Preserve the compiler driver, objects, static libraries, and flags;
        # skip the bundled resources POST_BUILD copy to the original target.
        cxx = next(i for i,item in enumerate(linker) if Path(item).name in ("clang++", "clang++-19", "g++", "c++"))
        end = linker.index("&&", cxx) if "&&" in linker[cxx:] else len(linker)
        linker = linker[cxx:end]
        linker[linker.index("-o") + 1] = str(output)
        linker.extend([str(probe), "-Wl,--wrap=SDL_RenderPresent"])
        subprocess.run(linker, cwd=build, check=True)
        env = {**os.environ, "SDL_VIDEODRIVER": "offscreen", "SDL_RENDER_DRIVER": "software",
               "SDL_AUDIODRIVER": "dummy", "HOME": str(tmp), "XDG_DATA_HOME": str(tmp),
               "XDG_CONFIG_HOME": str(tmp), "XDG_CACHE_HOME": str(tmp)}
        for v in ("DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR"):
            env.pop(v,None)
        runtime = build / "CasioEmuMsvc"
        # Locales and other resources still come from the isolated compiled app.
        for resource in ("locales", "roms.db"):
            if (runtime / resource).exists():
                (tmp / resource).symlink_to(runtime / resource)
        try:
            result = subprocess.run([str(output), "imgui=1", f"model={models / 'fixture-cwii'}"],
                                    env=env, cwd=tmp, capture_output=True, text=True, timeout=25)
        except subprocess.TimeoutExpired as error:
            print((error.stdout or b"").decode(errors="replace")[-6000:])
            print((error.stderr or b"").decode(errors="replace")[-3000:])
            raise
        print(result.stdout[-6000:])
        print(result.stderr[-3000:])
        result.check_returncode()
        assert "3 rendered ImGui frames, key down/up" in result.stdout


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    smoke(parser.parse_args().build)
