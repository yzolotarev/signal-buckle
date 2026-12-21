#!/usr/bin/env python3
"""Turns the generated raw images (assets/raw/*, prompts next to them) into the editor's resources.
label.png: clean circular cut, transparent spindle hole, 2x size for a 130 px label.
backdrop.png: dark texture cropped to the editor size (1100 x 820).
usage: python3 tools/make_gui_assets.py   (from the repository root)"""
from PIL import Image, ImageDraw, ImageFilter

LABEL_PX = 260                    # drawn at 130 px, sharp on 2x screens
W, H = 1100, 820

src = Image.open("assets/raw/label/label_raw.png").convert("RGBA")
n = min(src.size)
src = src.crop(((src.width - n) // 2, (src.height - n) // 2, (src.width + n) // 2, (src.height + n) // 2))
S = 4 * LABEL_PX                  # supersampled mask for a smooth edge
img = src.resize((S, S), Image.LANCZOS)
mask = Image.new("L", (S, S), 0)
d = ImageDraw.Draw(mask)
edge = int(S * 0.0075)            # cut the ragged printed edge
d.ellipse((edge, edge, S - 1 - edge, S - 1 - edge), fill=255)
hole = S * 0.032
d.ellipse((S / 2 - hole, S / 2 - hole, S / 2 + hole, S / 2 + hole), fill=0)
img.putalpha(mask)
img.resize((LABEL_PX, LABEL_PX), Image.LANCZOS).save("plugin/resources/label.png", optimize=True)

bg = Image.open("assets/raw/backdrop/backdrop_raw.png").convert("RGB")
k = max(W / bg.width, H / bg.height)
bg = bg.resize((round(bg.width * k), round(bg.height * k)), Image.LANCZOS)
x0, y0 = (bg.width - W) // 2, (bg.height - H) // 2
bg.crop((x0, y0, x0 + W, y0 + H)).save("plugin/resources/backdrop.png", optimize=True)
print("plugin/resources/label.png", "plugin/resources/backdrop.png")
