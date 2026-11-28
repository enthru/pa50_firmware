#!/usr/bin/env python3
"""preview_png.py <dir> <out.png> — combine the PBM screens from make preview
into one image (x3, "OLED" look: cyan on black) for viewing."""
import sys
from pathlib import Path
from PIL import Image, ImageDraw

d, out = Path(sys.argv[1]), sys.argv[2]
files = sorted(d.glob('*.pbm'))
sc, pad, cols = 3, 14, 4
w, h = 128 * sc + pad, 64 * sc + pad + 12
rows = (len(files) + cols - 1) // cols
img = Image.new('RGB', (cols * w, rows * h), (40, 40, 40))
dr = ImageDraw.Draw(img)
for i, f in enumerate(files):
    src = Image.open(f).convert('L').resize((128 * sc, 64 * sc), Image.NEAREST)
    x, y = (i % cols) * w + pad // 2, (i // cols) * h + 12
    tile = Image.new('RGB', src.size, (0, 0, 0))
    tile.paste((120, 220, 255), mask=Image.eval(src, lambda v: 255 - v))
    img.paste(tile, (x, y))
    dr.text((x, y - 11), f.stem, fill=(220, 220, 220))
img.save(out)
