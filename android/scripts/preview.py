"""Draws the screens written by `AndroidLogicTests --dump <folder>` the way the launcher's HudOverlay does (Skia-like
antialiasing per shape). Needs Pillow. usage: preview.py <folder> [font.ttf]"""
import json
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

W, H, S = 2712, 1220, 3
folder = Path(sys.argv[1])
font_file = sys.argv[2] if len(sys.argv) > 2 else "C:/Windows/Fonts/YuGothM.ttc"


def shape(canvas, box, color, draw):
    """One antialiased shape, blended on its own as Canvas does: touching shapes really show their seams."""
    x0, y0 = max(0, int(box[0]) - 2), max(0, int(box[1]) - 2)
    x1, y1 = min(W, int(box[2]) + 3), min(H, int(box[3]) + 3)
    if x1 <= x0 or y1 <= y0:
        return
    mask = Image.new("L", ((x1 - x0) * S, (y1 - y0) * S))
    draw(ImageDraw.Draw(mask), lambda x, y: ((x - x0) * S, (y - y0) * S))
    alpha = color >> 24
    mask = mask.resize((x1 - x0, y1 - y0), Image.BOX).point(lambda v: v * alpha // 255)
    canvas.paste((color >> 16 & 255, color >> 8 & 255, color & 255), (x0, y0), mask)


for file in sorted(folder.glob("*.json")):
    canvas = Image.new("RGB", (W, H))
    d = ImageDraw.Draw(canvas)
    for y in range(H):  # sky and grass
        d.line((0, y, W, y), fill=(120, 167, 255 - y // 12) if y < 640 else (88, 140 - (y - 640) // 12, 62))
    for kind, x, y, x2, y2, x3, y3, size, color, text in json.loads(file.read_text(encoding="utf-8")):
        if kind == 0:
            font = ImageFont.truetype(font_file, max(1, round(size)))
            rgb = (color >> 16 & 255, color >> 8 & 255, color & 255)
            layer = Image.new("L", (W, H))
            ImageDraw.Draw(layer).text((x, y), text, font=font, fill=color >> 24, anchor="ms")
            canvas.paste((0, 0, 0), (1, 1), layer)
            canvas.paste(rgb, (0, 0), layer)
        elif kind == 1:
            shape(canvas, (x, y, x + x2, y + y2), color,
                  lambda m, p: m.rounded_rectangle((*p(x, y), *p(x + x2, y + y2)), x3 * S, fill=255))
        elif kind == 2:
            shape(canvas, (x - size, y - size, x + size, y + size), color,
                  lambda m, p: m.ellipse((*p(x - size, y - size), *p(x + size, y + size)), fill=255))
        elif kind == 3:
            xs, ys = (x, x2, x3), (y, y2, y3)
            shape(canvas, (min(xs), min(ys), max(xs), max(ys)), color, lambda m, p: m.polygon([p(a, b) for a, b in zip(xs, ys)], fill=255))
        else:
            n = max(1e-6, ((x2 - x) ** 2 + (y2 - y) ** 2) ** 0.5)
            nx, ny = -(y2 - y) / n * size / 2, (x2 - x) / n * size / 2
            pts = [(x + nx, y + ny), (x2 + nx, y2 + ny), (x2 - nx, y2 - ny), (x - nx, y - ny)]
            shape(canvas, (min(a for a, _ in pts), min(b for _, b in pts), max(a for a, _ in pts), max(b for _, b in pts)), color,
                  lambda m, p: m.polygon([p(a, b) for a, b in pts], fill=255))
    canvas.save(file.with_suffix(".png"))
    print(file.with_suffix(".png"))
