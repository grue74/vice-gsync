import argparse
import hashlib
import subprocess
import tarfile
import urllib.request
from pathlib import Path


PINS = (
    ("glslang", "https://github.com/KhronosGroup/glslang/archive/refs/tags/16.7.0.tar.gz",
     "68b6beb0d4575fdac61b0530a46a427993543124f751fd08954048b4bf6ec04e",
     ["-DENABLE_OPT=OFF", "-DGLSLANG_TESTS=OFF", "-DENABLE_GLSLANG_BINARIES=ON"]),
    ("spirv-cross", "https://github.com/KhronosGroup/SPIRV-Cross/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz",
     "f708982e88b763ef5b0394ed468fc2c3628f68cdab89f2e7a946cd628c04e721",
     ["-DSPIRV_CROSS_ENABLE_TESTS=OFF"]),
)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    directory = args.directory.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    for name, url, digest, options in PINS:
        archive = directory / f"{name}.tar.gz"
        urllib.request.urlretrieve(url, archive)
        if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
            raise RuntimeError(f"checksum mismatch: {url}")
        source = directory / f"{name}-source"
        source.mkdir(exist_ok=True)
        with tarfile.open(archive) as tar:
            members = tar.getmembers()
            prefix = members[0].name.split("/")[0] + "/"
            for member in members:
                if member.name.startswith(prefix):
                    member.name = member.name[len(prefix):]
                    if member.name:
                        tar.extract(member, source, filter="data")
        build = directory / f"{name}-build"
        subprocess.run(["cmake", "-S", str(source), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
                        f"-DCMAKE_INSTALL_PREFIX={directory / 'install'}", *options], check=True)
        subprocess.run(["cmake", "--build", str(build), "--parallel", "2"], check=True)
        subprocess.run(["cmake", "--install", str(build)], check=True)


if __name__ == "__main__":
    main()
