"""Run the fast-only diagnostic with a recording SPI bus and simulated BUSY."""
from pathlib import Path
import subprocess
import tempfile
import zlib

src = Path(__file__).resolve().parents[1] / "app/src"
diag = (src / "ssd1683_diag.c").read_text()
bus = (src / "panel_bus.h").read_text()
host = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stdbool.h>
#define SSD1683_FAST_FULL
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) ((void)0)
#define ARG_UNUSED(x)
#define K_SECONDS(x) (x)
typedef void *panel_source;
static int pulse;
#define reset_panel() 0
static int command(uint8_t op) {
    printf("C%02x\n", op);
    pulse = op == 0x20;
    return 0;
}
static int send_bytes(bool data, uint8_t *p, size_t n) {
    printf("D");
    while (n--) printf("%02x", *p++);
    puts("");
    return 0;
}
static int wait_ready(bool edge) { pulse = 0; return 0; }
#define gpio_pin_get_dt(pin) pulse
#define gpio_pin_set_dt(pin,value) (printf("R%d\n",value),0)
#define k_msleep(ms) ((void)0)
#define k_usleep(us) ((void)0)
#define k_sleep(s) printf("S%d\n",s)
#define k_uptime_get_32() 0u
"""
host += bus[bus.index("#define TRY"):bus.index("static int send_bytes")]
host += diag[diag.index("enum pattern"):diag.index("int main")]
host += "int main(void) { return refresh(NULL,NULL,NULL,NULL,0); }"
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "diag"
    subprocess.run(["cc", "-std=c11", "-I", src, "-x", "c", "-", "-o", exe],
                   input=host, text=True, check=True)
    actual = subprocess.check_output([exe], text=True).splitlines()

area = "C11 D03 C44 D0031 C45 D00002b01 C4e D00 C4f D0000".split()
init = "R1 R0 C12 C01 D2b0100 C3c D05 C18 D80".split() + area
expected = []
for i, left in enumerate([24, 280, 152, None, 24, 280, None]):
    if i in (4, 5):
        expected += ["C10", "D03"]
    if i in (0, 4, 5, 6):
        expected += init
    bw = bytearray([255]) * 15000
    if left is not None:
        for y in range(90, 210):
            for x in range(left, left + 96):
                bw[y * 50 + x // 8] &= ~(128 >> (x % 8))
    red = bytes(15000)
    expected += area + ["C24", "D" + bw.hex()] + area + ["C26", "D" + red.hex()]
    if i in (0, 6):
        expected += "C22 Df7 C20".split()
    else:
        expected += "C1a D5a00 C22 D91 C20 C22 Dc7 C20".split()
    expected.append("S15")
    print(f"frame {i+1} BW={zlib.crc32(bw):08x} red={zlib.crc32(red):08x}")
expected += ["C10", "D03"]
assert len(actual) == len(expected), (len(actual), len(expected))
for index, (got, want) in enumerate(zip(actual, expected)):
    assert got == want, (index, got[:16], want[:16], len(got), len(want))
