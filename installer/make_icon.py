#!/usr/bin/env python3
"""Make installer/icon.ico (setup + shortcut icon) and installer/icon.icns
(the macOS app's icon) from installer/icon.jpg.

Crops to the hat and chips so the picture still reads at 16 px, then writes
one .ico holding 16, 24, 32, 48, 64, 128 and 256 px images, and one .icns up
to 1024 px in the rounded, padded shape macOS icons have.

Usage: python installer/make_icon.py   (needs Pillow)
"""
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
SIZES = [16, 24, 32, 48, 64, 128, 256]
MAC_SIZE, MAC_ART, MAC_RADIUS = 1024, 824, 185     # Apple's icon grid


def mac_icon(crop: Image.Image) -> Image.Image:
    art = crop.resize((MAC_ART, MAC_ART), Image.LANCZOS)
    mask = Image.new("L", (MAC_ART * 4, MAC_ART * 4), 0)      # 4x, for smooth corners
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, MAC_ART * 4 - 1, MAC_ART * 4 - 1),
                                           MAC_RADIUS * 4, fill=255)
    out = Image.new("RGBA", (MAC_SIZE, MAC_SIZE), (0, 0, 0, 0))
    pad = (MAC_SIZE - MAC_ART) // 2
    out.paste(art, (pad, pad), mask.resize((MAC_ART, MAC_ART), Image.LANCZOS))
    return out


def main() -> None:
    src = Image.open(HERE / "icon.jpg").convert("RGB")
    w, h = src.size
    side = int(min(w, h) * 0.70)          # the hat, money and chips; less felt
    cx, cy = int(w * 0.50), int(h * 0.47)
    left = max(0, min(w - side, cx - side // 2))
    top = max(0, min(h - side, cy - side // 2))
    crop = src.crop((left, top, left + side, top + side))
    square = crop.resize((256, 256), Image.LANCZOS)
    square.save(HERE / "icon.ico", sizes=[(s, s) for s in SIZES])
    print(f"wrote {HERE / 'icon.ico'} ({', '.join(map(str, SIZES))} px)")
    mac_icon(crop).save(HERE / "icon.icns")
    print(f"wrote {HERE / 'icon.icns'}")


if __name__ == "__main__":
    main()
