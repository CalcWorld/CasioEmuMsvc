"""Generate disposable Android instrumentation models from the native smoke ROM."""
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
from native_server_smoke import make_models, make_browser_model

output = Path(sys.argv[1])
with tempfile.TemporaryDirectory() as temp:
    models = Path(temp) / "models"
    make_models(models)
    make_browser_model(models)
    source = models / "fixture-browser"
    # Reflect two independent matrix contacts on LCD dots 6 and 5. Also
    # store the contact mask at RAM 0x9000 to verify immediate background
    # persistence rather than merely observing UI state.
    config=json.loads((source/"config.json").read_text())
    config["buttons"].append({"rect":{"x":26,"y":76,"w":20,"h":16},"kiko":0x12,"keyname":"2"})
    (source/"config.json").write_text(json.dumps(config))
    rom = bytearray((source / "test.bin").read_bytes())
    boot = (0x0001,0x9011,0xF03D, 0x0015,0x9011,0xF031,
            0x001F,0x9011,0xF032, 0x0002,0x9011,0xF046,0x01FF)
    loop = 0x100 + 2 * len(boot)
    sample = (0x9010,0xF040,0x2006,0x4006,0x8017,0xC9FA,
              0x8100,0x9011,0xF820,0x9011,0x9000,0xF000,loop)
    struct.pack_into("<" + "H"*len(boot+sample), rom, 0x100, *(boot+sample))
    (source / "test.bin").write_bytes(rom)
    for name in ("fixture-browser", "fixture-second"):
        target = output / "models" / name
        target.mkdir(parents=True, exist_ok=True)
        for file in ("config.json", "face.svg", "test.bin"):
            shutil.copy2(source / file, target / file)
        cfg = json.loads((target / "config.json").read_text())
        cfg["model_name"] = name
        (target / "config.json").write_text(json.dumps(cfg))
