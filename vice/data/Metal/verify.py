import hashlib
import json
from pathlib import Path


def verify(directory):
    generated = directory / "generated"
    manifest = json.loads((generated / "manifest.json").read_text())
    expected = {directory / "crt.hlsl": manifest["source"]}
    expected.update({generated / name: digest for name, digest in manifest["files"].items()})
    for path, digest in expected.items():
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise RuntimeError(f"stale generated CRT shader: {path}")


if __name__ == "__main__":
    verify(Path(__file__).resolve().parent)
