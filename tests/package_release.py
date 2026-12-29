"""Check release routing without uploading files or changing the live index."""
import json
import struct
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from package_release import package
from ota_budget import verify_ota_budget


for model, limit in (("FBE_TH_1", 300 * 1024), ("FBE_WD_1", 350 * 1024), ("FBE_WD_2", 350 * 1024)):
    verify_ota_budget(model, "dev", limit)
    verify_ota_budget(model, "prod", limit - 1)
    try:
        verify_ota_budget(model, "prod", limit)
    except ValueError:
        pass
    else:
        raise AssertionError(f"{model} accepted an OTA at the production limit")


def fixtures(root, wd_type):
    for model, kind in (("FBE_TH_1", 1), ("FBE_WD_1", wd_type), ("FBE_WD_2", 3)):
        build = root / f"build-{model}"
        (build / "app/zephyr").mkdir(parents=True)
        for name in ("app/zephyr/zephyr.signed.bin", "frostbee_complete.hex", "size.txt"):
            (build / name).write_text(model)
        (build / "test.zigbee").write_bytes(
            struct.pack("<I6xHHI", 0x0BEEF11E, 0x1234, kind, 0x01020003))


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    fixtures(root, 2)
    package(root, "owner/repo", "v1.2.3")
    th, wd, wd2 = json.loads((root / "ota_index.json").read_text())
    for entry, model, kind in ((th, "FBE_TH_1", 1), (wd, "FBE_WD_1", 2), (wd2, "FBE_WD_2", 3)):
        stem = f"frostbee-{model}-v1.2.3"
        assert entry == {
            "url": f"https://github.com/owner/repo/releases/download/v1.2.3/{stem}.zigbee",
            "manufacturerCode": 4660, "imageType": kind, "fileVersion": 0x01020003,
        }
        assert (root / "release" / f"{stem}-complete.hex").read_text() == model
    assert (root / "release/frostbee.zigbee").read_bytes() == (
        root / "build-FBE_TH_1/test.zigbee").read_bytes()

for wd_type, tag in ((3, "v1.2.3"), (1, "v1.2.3"), (2, "v1.2.4")):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        fixtures(root, wd_type)
        try:
            package(root, "owner/repo", tag)
        except ValueError:
            assert not (root / "ota_index.json").exists()
        else:
            raise AssertionError("Mismatched OTA accepted")
