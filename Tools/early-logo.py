"""Pack the existing LogoDxe BMP for SEC, before HII or a heap exists."""
from pathlib import Path
import struct

bmp = Path("Drivers/LogoDxe/Logo.bmp").read_bytes()
offset, _, width, height, planes, depth, compression = struct.unpack_from("<IIiiHHI", bmp, 10)
if bmp[:2] != b"BM" or (planes, depth, compression) != (1, 24, 0) or not (width > 1 and height > 1):
    raise ValueError("Expected bottom-up 24-bit RGB BMP")
stride = (width * 3 + 3) & ~3
# Leave 24 pixels on either side of the narrowest (480 px) panel.
dest_w = min(432, width)
dest_h = max(1, (height * dest_w + width // 2) // width)
rows = []
for y in range(dest_h):
    start = offset + (height - 1 - y * height // dest_h) * stride
    pixels = []
    for x in range(dest_w):
        i = start + x * width // dest_w * 3
        pixels.append("{%d,%d,%d}" % tuple(bmp[i:i+3]))
    rows.append("{" + ",".join(pixels) + "}")
output = Path("workspace/EarlyLogo.h")
output.parent.mkdir(exist_ok=True)
data = f"STATIC CONST UINT8 mLogo[{dest_h}][{dest_w}][3] = {{\n" + ",\n".join(rows) + "\n};\n"
if not output.exists() or output.read_text() != data:
    output.write_text(data)
size = output.with_name("LogoSize.h")
defines = f"#define LOGO_WIDTH {dest_w}u\n#define LOGO_HEIGHT {dest_h}u\n"
if not size.exists() or size.read_text() != defines:
    size.write_text(defines)
