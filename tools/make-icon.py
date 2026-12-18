# Builds Rowan's app icon set from the transparent logo.
# Usage: python tools/make-icon.py app/resources/icons/logo-source.png app/resources/icons  (needs Pillow)
#
# Where the sources come from: the Rowan symbol artwork. logo-source.png is its 1024 px master;
# logo-small-16.png, -24 and -32 are its simpler drawings made for small sizes, used as they are for
# those sizes. The trunk is #9C6B46 so it shows on dark backgrounds.
import os, sys
from PIL import Image, ImageFilter
src, out = sys.argv[1], sys.argv[2]
logo = Image.open(src).convert("RGBA")
logo = logo.crop(logo.getbbox())                      # trim empty edges
side = max(logo.size)
pad = round(side * 0.04)                               # a little breathing room
canvas = Image.new("RGBA", (side + 2 * pad, side + 2 * pad), (0, 0, 0, 0))
canvas.paste(logo, ((canvas.width - logo.width) // 2, (canvas.height - logo.height) // 2), logo)
master = canvas.resize((1024, 1024), Image.LANCZOS)
small = {n: os.path.join(os.path.dirname(src), f"logo-small-{n}.png") for n in (16, 24, 32)}

def sized(n):
    if n in small and os.path.exists(small[n]):        # the purpose-made small drawing
        return Image.open(small[n]).convert("RGBA")
    img = master.resize((n, n), Image.LANCZOS)
    if n <= 48:                                        # small sizes lose edge detail; sharpen a touch
        img = img.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=2))
    return img

sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
sized(256).save(f"{out}/rowan.ico", sizes=[(n, n) for n in sizes],
                append_images=[sized(n) for n in sizes])
for n in (16, 24, 32, 48, 64, 128, 256, 512):
    sized(n).save(f"{out}/rowan-{n}.png", optimize=True)
print("square", canvas.size, "->", out)
