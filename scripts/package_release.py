"""Stage all verified PROD builds and a tag-specific Zigbee2MQTT index."""
import json
import re
import shutil
import struct
import sys
from pathlib import Path


def package(root, repository, tag):
    if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
        raise ValueError("Expected vX.Y.Z")
    major, minor, patch = map(int, tag[1:].split("."))
    expected = int.from_bytes(bytes([major, minor, 0, patch]), "big")
    assets = root / "release"
    assets.mkdir()
    entries = []
    for model, image_type in (("FBE_TH_1", 1), ("FBE_WD_1", 2), ("FBE_WD_2", 3)):
        build = root / f"build-{model}"
        ota, = build.glob("*.zigbee")
        magic, manufacturer, kind, version = struct.unpack_from("<I6xHHI", ota.read_bytes())
        if (magic, manufacturer, kind, version) != (0x0BEEF11E, 0x1234, image_type, expected):
            raise ValueError(f"Unexpected OTA header for {model} {tag}")
        stem = f"frostbee-{model}-{tag}"
        name = f"{stem}.zigbee"
        shutil.copyfile(ota, assets / name)
        shutil.copyfile(build / "frostbee_complete.hex", assets / f"{stem}-complete.hex")
        shutil.copyfile(build / "app/zephyr/zephyr.signed.bin", assets / f"{stem}-signed.bin")
        shutil.copyfile(build / "size.txt", assets / f"{stem}-size.txt")
        entries.append({
            "url": f"https://github.com/{repository}/releases/download/{tag}/{name}",
            "manufacturerCode": manufacturer,
            "imageType": kind,
            "fileVersion": version,
        })
    # Preserve the stable download URL used by older TH installations.
    shutil.copyfile(assets / f"frostbee-FBE_TH_1-{tag}.zigbee", assets / "frostbee.zigbee")
    (root / "ota_index.json").write_text(json.dumps(entries, indent=2) + "\n")


if __name__ == "__main__":
    package(Path.cwd(), sys.argv[1], sys.argv[2])
