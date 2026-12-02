import argparse
import subprocess
from pathlib import Path
from verify import verify


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=Path)
    parser.add_argument("work", type=Path)
    args = parser.parse_args()
    source = Path(__file__).resolve().parent
    verify(source)
    args.work.mkdir(parents=True, exist_ok=True)
    objects = []
    for name in ("nearest", "vs_main", "ps_afterglow", "ps_glow_h", "ps_glow_v", "ps_screen"):
        shader = source / "nearest.metal" if name == "nearest" else source / "generated" / f"{name}.metal"
        air = args.work / f"{name}.air"
        subprocess.run(["xcrun", "-sdk", "macosx", "metal", "-std=macos-metal2.1",
                        "-mmacosx-version-min=10.15.4", "-c", str(shader), "-o", str(air)], check=True)
        objects.append(str(air))
    subprocess.run(["xcrun", "-sdk", "macosx", "metallib", *objects, "-o", str(args.output)], check=True)


if __name__ == "__main__":
    main()
