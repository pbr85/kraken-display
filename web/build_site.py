#!/usr/bin/env python3
"""Puts the flash page together from a finished build of m28_alarms.

    python3 web/build_site.py <version> <source url> <output directory>

The firmware goes out in four parts instead of the factory image: that one
fills the gap at 0x9000 and would erase the settings on every update.
"""
import base64
import hashlib
import io
import json
import pathlib
import shutil
import sys
import tarfile
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / ".pio/build/m28_alarms"

# Served from our own page, so what runs in the visitor's browser with access
# to their USB port is this exact package and not whatever a CDN hands out.
TOOL_URL = "https://registry.npmjs.org/esp-web-tools/-/esp-web-tools-10.5.2.tgz"
TOOL_SHA512 = "i5qsHv1bnrb/9gmKEN7qIaDTMOMy6OctrgFVXStrU2s79erY2Z7IKydveNk0eDhQTarfwyR4eXspOUIF6kYawg=="

NVS = (0x9000, 0xE000)
# Where each part starts, and where the next region begins.
PARTS = [("bootloader.bin", 0x0, 0x8000), ("partitions.bin", 0x8000, 0x9000),
         ("otadata.bin", 0xE000, 0x10000), ("firmware.bin", 0x10000, None)]


def main(version, source, out):
    out = pathlib.Path(out)
    if out.exists():
        sys.exit(f"{out} exists already")
    factory = (BUILD / "firmware.factory.bin").read_bytes()
    app = (BUILD / "firmware.bin").read_bytes()
    if factory[0x10000:] != app:
        sys.exit("factory image and firmware.bin are not from the same build")
    if set(factory[NVS[0]:NVS[1]]) != {0xFF}:
        sys.exit("the factory image holds data where the settings live: partition table changed?")

    out.mkdir(parents=True)
    # Cut from the factory image, so the parts are what esptool would write.
    for name, start, end in PARTS:
        data = factory[start:end].rstrip(b"\xff") if end else factory[start:]
        data += b"\xff" * (-len(data) % 4)
        (out / name).write_bytes(data)

    manifest = {
        "name": "Kraken Display",
        "version": version,
        "new_install_prompt_erase": True,
        "new_install_improv_wait_time": 0,  # the setup is on the display, not over USB
        "builds": [{"chipFamily": "ESP32-S3",
                    "parts": [{"path": n, "offset": o} for n, o, _ in PARTS]}],
    }
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    package = urllib.request.urlopen(TOOL_URL, timeout=60).read()
    if base64.b64encode(hashlib.sha512(package).digest()).decode() != TOOL_SHA512:
        sys.exit("esp-web-tools: checksum does not match")
    tool = out / "esp-web-tools"
    tool.mkdir()
    with tarfile.open(fileobj=io.BytesIO(package)) as tar:
        for m in tar.getmembers():
            p = pathlib.PurePosixPath(m.name)
            if m.isfile() and (str(p.parent) == "package/dist/web" or str(p) == "package/LICENSE"):
                (tool / p.name).write_bytes(tar.extractfile(m).read())

    page = (ROOT / "web/index.html").read_text()
    (out / "index.html").write_text(page.replace("@VERSION@", version).replace("@SOURCE@", source))
    for f in ("web/screen.png", "LICENSE", "THIRD-PARTY-LICENSES.txt"):
        shutil.copy(ROOT / f, out)
    (out / "SHA256SUMS").write_text("".join(
        f"{hashlib.sha256((out / n).read_bytes()).hexdigest()}  {n}\n" for n, _, _ in PARTS))


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
