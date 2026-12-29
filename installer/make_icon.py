#!/usr/bin/env python3
"""Make installer/icon.icns (the macOS app's icon) from installer/icon.png.

The badge is round with a transparent background, so it goes on the canvas as
it is, at the size macOS icons have inside their 1024 px.

The Windows icons are drawn for every size and not made here: installer/icon.ico
(the game's, the same file as src/game/res/OpenGangsters.ico) and
installer/setup.ico (the setup's).

Usage: python installer/make_icon.py   (needs Pillow)
"""
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent
MAC_SIZE, MAC_ART = 1024, 880


def main() -> None:
    art = Image.open(HERE / "icon.png").convert("RGBA").resize((MAC_ART, MAC_ART), Image.LANCZOS)
    out = Image.new("RGBA", (MAC_SIZE, MAC_SIZE), (0, 0, 0, 0))
    pad = (MAC_SIZE - MAC_ART) // 2
    out.alpha_composite(art, (pad, pad))
    out.save(HERE / "icon.icns")
    print(f"wrote {HERE / 'icon.icns'}")


if __name__ == "__main__":
    main()
