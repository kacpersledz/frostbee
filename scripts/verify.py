"""Check the signed sysbuild outputs and construct the initial SWD image."""
import hashlib
import re
import struct
import sys
from pathlib import Path

import cbor2
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from elftools.elf.elffile import ELFFile
from intelhex import IntelHex

from ota_budget import verify_ota_budget

if not __debug__:
    raise RuntimeError("Run verification without Python optimization")

root = Path(__file__).resolve().parents[1]
out, profile, key = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
model = sys.argv[4] if len(sys.argv) > 4 else "FBE_TH_1"
image_type = {"FBE_TH_1": 1, "FBE_WD_1": 2, "FBE_WD_2": 3}[model]
app = out / "app/zephyr"
boot = out / "mcuboot/zephyr"
capacity = 450560
layout = {
    "nrf5_mbr": (0, 0x1000),
    "boot_partition": (0x1000, 0x10000),
    "slot0_partition": (0x11000, 0x70000),
    "slot1_partition": (0x81000, 0x70000),
    "zboss_nvram": (0xf1000, 0x8000),
    "zboss_product_config": (0xf9000, 0x7000),
}


def inspect(folder, chosen, start, required, disabled=""):
    cfg = dict(re.findall(r"^CONFIG_(\w+)=(.*)$", (folder / ".config").read_text(), re.M))
    for name in ("LTO SIZE_OPTIMIZATIONS " + required).split():
        assert cfg.get(name) == "y", name
    for name in disabled.split():
        assert cfg.get(name) != "y", name
    dts = (folder / "zephyr.dts").read_text()
    assert f"zephyr,code-partition = &{chosen};" in dts
    for name, pair in layout.items():
        node = dts.split(name + ": partition@")[1].split("};")[0]
        reg = re.search(r"reg = <([^>]+)>", node)[1].split()
        assert tuple(int(n, 0) for n in reg) == pair, name

    link_map = (folder / "zephyr.map").read_text()
    assert re.search(r"^FLASH\s+0x0*%x\s" % start, link_map, re.M | re.I)
    with (folder / "zephyr.elf").open("rb") as stream:
        elf = ELFFile(stream)
        symbols = elf.get_section_by_name(".symtab")
        vector, = symbols.get_symbol_by_name("_vector_start")
        assert vector["st_value"] == start + (512 if folder == app else 0)
        if folder == app:
            def symbol_bytes(name):
                symbol, = symbols.get_symbol_by_name(name)
                section = elf.get_section(symbol["st_shndx"])
                offset = symbol["st_value"] - section["sh_addr"]
                return section.data()[offset:offset + symbol["st_size"]]

            weather = model != "FBE_TH_1"
            # ZBOSS packed simple descriptor: server count, client count, cluster IDs.
            servers = [0, 3, 1, 0x0402, 0x0405] + ([0x0403] if weather else [])
            clients = [0x000a, 0xfc71, 3] if weather else [3]
            desc = symbol_bytes("simple_desc_frostbee_ep")
            assert desc[6:] == struct.pack("<BB" + "H" * (len(servers) + len(clients)),
                                           len(servers), len(clients), *servers, *clients)
            assert bool(symbols.get_symbol_by_name("pressure_attr_list")) == weather
            if weather:
                # After the 10-byte cluster revision entry: ID, signed int16, read/report.
                assert struct.unpack_from("<HBB", symbol_bytes("pressure_attr_list"), 10) == (0, 0x29, 5)
                for option in ("MODE_FORCED", "TEMP_OVER_1X", "HUMIDITY_OVER_1X",
                               "PRESS_OVER_1X", "FILTER_OFF"):
                    assert cfg["BME280_" + option] == "y"

            # Strong overrides in the old firmware, also used with the new archive.
            for name, size in {"gc_iobuf_pool": 4264, "gc_bufs_busy_bitmap": 4,
                               "gc_cb_q": 180, "gc_nwk_in_q": 28, "gc_aps_retrans": 30,
                               "gc_dups_table": 32 * 3, "gc_aps_dups_table_size": 4}.items():
                symbol, = symbols.get_symbol_by_name(name)
                assert symbol["st_size"] == size and symbol["st_info"]["bind"] != "STB_WEAK", name
            # OTA pacing reads the initialized count separately from table storage.
            count, = symbols.get_symbol_by_name("gc_aps_dups_table_size")
            section = elf.get_section(count["st_shndx"])
            offset = count["st_value"] - section["sh_addr"]
            assert struct.unpack_from("<I", section.data(), offset) == (32,), "APS duplicate count"
        ram = max(s["sh_addr"] + s["sh_size"] for s in elf.iter_sections()
                  if s["sh_flags"] & 2 and 0x20000000 <= s["sh_addr"] < 0x20040000)
    return cfg, ram - 0x20000000


_, boot_ram = inspect(boot, "boot_partition", 0x1000,
    "BOOT_SWAP_USING_MOVE BOOT_VALIDATE_SLOT0 BOOT_SIGNATURE_TYPE_ECDSA_P256 "
    "FPROTECT", "DISABLE_FLASH_PATCH BOOT_VALIDATE_SLOT0_ONCE MCUBOOT_SERIAL "
    "SERIAL USB_DEVICE_STACK USB_DEVICE_STACK_NEXT MCUBOOT_USB_SUPPORT LOG")
diagnostics = "LOG SERIAL CONSOLE UART_CONSOLE USB_DEVICE_STACK_NEXT USBD_CDC_ACM_CLASS CDC_ACM_SERIAL_INITIALIZE_AT_BOOT"
cfg, ram = inspect(app, "slot0_partition", 0x11000,
    "FPU ZBOSS_PREBUILT_STACK_LTO ZBOSS_RESET_ON_ASSERT ZIGBEE_PRO_CORE_BEHAVIOR_R22 "
    "ZIGBEE_ROLE_END_DEVICE ZIGBEE_CHANNEL_SELECTION_MODE_MULTI MCUBOOT_BOOTLOADER_MODE_SWAP_USING_MOVE "
    + (diagnostics if profile == "dev" else ""),
    "ZIGBEE_FOTA_DOWNLOAD_RESUME DFU_MULTI_IMAGE_SAVE_PROGRESS DFU_TARGET_STREAM_SAVE_PROGRESS "
    + (diagnostics + " MCUBOOT_USB_SUPPORT USB_DEVICE_STACK USB_CDC_ACM PRINTK BOOT_BANNER NCS_BOOT_BANNER CBPRINTF_FP_SUPPORT"
       if profile == "prod" else ""))
if model != "FBE_TH_1":
    assert ram <= 0x3f800 and boot_ram <= 0x3f800, "retained RAM overlap"
    for folder in (app, boot):
        assert re.search(r"^RAM\s+0x20000000\s+0x0*3f800\b",
                         (folder / "zephyr.map").read_text(), re.M), f"{folder} retained RAM reservation"
for name, minimum in dict(MAIN_STACK_SIZE=4096, SYSTEM_WORKQUEUE_STACK_SIZE=2048,
                          HEAP_MEM_POOL_SIZE=4096, ZBOSS_DEFAULT_THREAD_STACK_SIZE=5120,
                          NRF_802154_RX_BUFFERS=16).items():
    assert int(cfg[name]) >= minimum, name
assert cfg["ZIGBEE_FOTA_ENDPOINT"] == "10" and cfg["ZIGBEE_FOTA_DATA_BLOCK_SIZE"] == "64"

raw = (app / "zephyr.bin").read_bytes()
assert int(cfg["ZIGBEE_FOTA_IMAGE_TYPE"], 0) == image_type
assert model.encode() in raw
assert (cfg.get("BME280") == "y") == (image_type != 1)
assert (cfg.get("SHT4X") == "y") == (image_type == 1)
build_date = (app.parent / "build_date.txt").read_text().strip()
assert re.fullmatch(r"[0-9]{8}", build_date) and build_date.encode() in raw, "Zigbee dateCode"
signed = (app / "zephyr.signed.bin").read_bytes()
loader = (boot / "zephyr.bin").read_bytes()
assert len(signed) <= capacity and len(loader) <= 65536
magic, header, protected, payload = struct.unpack_from("<I4xHHI", signed)
assert (magic, header, protected) == (0x96F3B83D, 512, 0)
assert len(raw) == payload + header and raw[header:] == signed[header:len(raw)]
major, minor, revision, patch = struct.unpack_from("<BBHI", signed, 20)
assert revision == 0 and patch <= 255
version = major << 24 | minor << 16 | patch

public = serialization.load_pem_private_key(key.read_bytes(), None).public_key()
assert isinstance(public.curve, ec.SECP256R1)
der = public.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
assert der in loader


def verify_image(image):
    # Zephyr signs BIN and HEX separately. ECDSA signatures can differ.
    assert image[:len(raw)] == signed[:len(raw)]
    assert len(image) <= capacity
    # Parse MCUboot TLVs independently of imgtool.
    pos = len(raw)
    magic, length = struct.unpack_from("<HH", image, pos)
    assert magic == 0x6907 and pos + length == len(image)
    pos += 4
    tlvs = {}
    while pos < len(image):
        tag, size = struct.unpack_from("<HH", image, pos)
        pos += 4
        assert tag not in tlvs and pos + size <= len(image)
        tlvs[tag] = image[pos:pos + size]
        pos += size
    assert tlvs[1] == hashlib.sha256(der).digest()
    assert tlvs[0x10] == hashlib.sha256(image[:len(raw)]).digest()
    public.verify(tlvs[0x22], image[:len(raw)], ec.ECDSA(hashes.SHA256()))
    return tlvs


tlvs = verify_image(signed)
ota_file, = out.glob("*.zigbee")
ota = ota_file.read_bytes()
assert struct.unpack_from("<IHHHHHI", ota) == (0x0BEEF11E, 256, 56, 0, 0x1234, image_type, version)
assert ota_file.name.startswith(f"1234-{image_type:04X}-")
assert int(ota_file.name.split("-")[2], 16) == version
assert struct.unpack_from("<IHI", ota, 52) == (len(ota), 0, len(ota) - 62)
assert ota[62:] == (out / "dfu_multi_image.bin").read_bytes()
end = 64 + struct.unpack_from("<H", ota, 62)[0]
assert cbor2.loads(ota[64:end]) == {"img": [{"id": 0, "size": len(signed)}]}
assert ota[end:] == signed

# Ignore only execution start metadata. IntelHex rejects duplicate data records.
complete = IntelHex()
for path, base in [(boot / "zephyr.hex", 0x1000), (app / "zephyr.signed.hex", 0x11000)]:
    image = IntelHex(str(path))
    image.start_addr = None
    assert image.minaddr() == base
    if base == 0x1000:
        assert image.maxaddr() < 0x11000 and image.tobinstr() == loader
    else:
        assert image.maxaddr() < base + capacity
        verify_image(image.tobinstr())
    complete.merge(image, overlap="error")
mbr = IntelHex(str(root / "app/nice_nano_mbr.hex"))
assert mbr.minaddr() == 0 and mbr.maxaddr() < 4096
complete.merge(mbr, overlap="error")
destination = str(out / "frostbee_complete.hex")
complete.write_hex_file(destination)
assert IntelHex(destination).todict() == complete.todict()
report = f"""Profile {profile}  version {major}.{minor}.{patch}  OTA 0x{version:08x}
Model {model}  manufacturer 0x1234  image type 0x{image_type:04x}
MCUboot SHA256 {hashlib.sha256(loader).hexdigest()}
Zigbee dateCode {build_date}
Application payload {payload} B
Raw BIN {len(raw)} B
Signed BIN {len(signed)} B
Free signed capacity {capacity-len(signed)} of {capacity} B
OTA {len(ota)} B ({len(ota)/1024:.2f} KiB)
Static RAM {ram} B
MCUboot BIN {len(loader)} B
MCUboot static RAM {boot_ram} B
Programmed flash including MBR {len(complete)} B
Segments (exclusive ends) {[(hex(a), hex(b)) for a,b in complete.segments()]}
Key SHA256 {tlvs[1].hex()}
Signed region SHA256 {tlvs[0x10].hex()}
"""
print(report)
(out / "size.txt").write_text(report)
verify_ota_budget(model, profile, len(ota))
