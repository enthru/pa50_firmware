#!/usr/bin/env python3
"""Renders a frame dumped by `cargo test pngs -- --ignored` (build/tui_N.jsonl) to PNG
for the README: python3 tools/tui_png.py ../../build/tui_1.jsonl ../../docs/pa50top.png"""
import json, sys
from PIL import Image, ImageDraw, ImageFont
src, dst = sys.argv[1], sys.argv[2]
rows = [json.loads(l) for l in open(src)]
CW, CH = 9, 18
mono = ImageFont.truetype('/System/Library/Fonts/Menlo.ttc', 15)
monob = ImageFont.truetype('/System/Library/Fonts/Menlo.ttc', 15, index=1)
BG = (26, 27, 38)
named = {'Reset': None}
img = Image.new('RGB', (CW*len(rows[0]), CH*len(rows)), BG)
d = ImageDraw.Draw(img)
def braille(x0, y0, ch, fg):
    v = ord(ch) - 0x2800
    dots = [(0,0,0x01),(0,1,0x02),(0,2,0x04),(1,0,0x08),(1,1,0x10),(1,2,0x20),(0,3,0x40),(1,3,0x80)]
    for cx, cy, bit in dots:
        if v & bit:
            px = x0 + 2 + cx*4; py = y0 + 2 + cy*4
            d.rectangle([px, py, px+2, py+2], fill=fg)
def blocks(x0, y0, ch, fg):
    if ch == '█': d.rectangle([x0, y0, x0+CW-1, y0+CH-1], fill=fg); return True
    if ch == '▀': d.rectangle([x0, y0, x0+CW-1, y0+CH//2-1], fill=fg); return True
    if ch == '▄': d.rectangle([x0, y0+CH//2, x0+CW-1, y0+CH-1], fill=fg); return True
    if ch == '━': d.rectangle([x0, y0+CH//2-1, x0+CW-1, y0+CH//2+1], fill=fg); return True
    if ch == '─': d.rectangle([x0, y0+CH//2, x0+CW-1, y0+CH//2], fill=fg); return True
    if ch == '│': d.rectangle([x0+CW//2, y0, x0+CW//2, y0+CH-1], fill=fg); return True
    return False
def hexc(c, default):
    if c is None or not c.startswith('#'): return default
    return tuple(int(c[i:i+2], 16) for i in (1,3,5))
for y, row in enumerate(rows):
    for x, (sym, fg, bg, bold) in enumerate(row):
        x0, y0 = x*CW, y*CH
        b = hexc(bg, BG); f = hexc(fg, (200,208,245))
        if b != BG: d.rectangle([x0, y0, x0+CW-1, y0+CH-1], fill=b)
        if not sym or sym == ' ': continue
        ch = sym[0]
        if 0x2800 <= ord(ch) <= 0x28ff: braille(x0, y0, ch, f); continue
        if blocks(x0, y0, ch, f): continue
        d.text((x0, y0+1), sym, font=monob if bold else mono, fill=f)
img.save(dst)
