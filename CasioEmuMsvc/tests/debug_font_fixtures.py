"""Generate fresh models for frontend/test/debug-font-tabs.mjs in an empty models directory."""
import json
from pathlib import Path
import sys
from native_server_smoke import make_models


def main(root):
    if root.exists() and any(root.iterdir()):
        raise ValueError("Use an empty test models directory")
    make_models(root)
    source = root / "fixture-cwii"
    target = root / "fixture-font-t4x"
    target.mkdir()
    cfg = json.loads((source / "config.json").read_text(encoding="utf-8"))
    cfg.update(model_name=target.name, hardware_id=13, csr_mask=0,
               status=[dict(sprite="rsd_status", byte=0, bit=0)])
    cfg["sprites"]["rsd_status"] = cfg["sprites"]["rsd_pixel"]
    (target / "config.json").write_text(json.dumps(cfg), encoding="utf-8")
    (target / "face.svg").write_bytes((source / "face.svg").read_bytes())
    (target / "zero.bin").write_bytes(bytes(0x20000))


if __name__ == "__main__":
    main(Path(sys.argv[1]))
