# SPDX-License-Identifier: MIT
"""Verify the standalone DEV image and merge it with MCUboot and the MBR."""
from pathlib import Path
import subprocess
import sys
from intelhex import IntelHex

out, key = map(Path, sys.argv[1:])
app = out / "app/zephyr"
cfg = (app / ".config").read_text().splitlines()
for name in ("LOG", "LOG_BACKEND_UART", "UART_CONSOLE", "UART_LINE_CTRL", "USBD_CDC_ACM_CLASS",
             "CDC_ACM_SERIAL_INITIALIZE_AT_BOOT"):
    assert f"CONFIG_{name}=y" in cfg, name
assert "CONFIG_ZIGBEE_ADD_ON=y" not in cfg
assert b"SSD1683 DIAGNOSTIC" in (app / "zephyr.bin").read_bytes()
signed = app / "zephyr.signed.hex"
subprocess.run(["imgtool", "verify", "-k", key, signed], check=True)
result = IntelHex()
for path, start, end in [
    (Path(__file__).resolve().parents[1] / "app/nice_nano_mbr.hex", 0, 0x1000),
    (out / "mcuboot/zephyr/zephyr.hex", 0x1000, 0x11000),
    (signed, 0x11000, 0x81000),
]:
    part = IntelHex(str(path))
    part.start_addr = None
    assert part.minaddr() == start and part.maxaddr() < end
    result.merge(part, overlap="error")
dest = str(out / "wd2_ssd1683_diag.hex")
result.write_hex_file(dest)
assert result.todict() == IntelHex(dest).todict()
print(dest)
