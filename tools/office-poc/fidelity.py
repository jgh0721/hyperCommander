# /// script
# dependencies = ["pymupdf==1.26.7", "pillow>=11,<13"]
# ///
"""Compare the largest connected marker in Office PDF page 1 and browser captures."""
from collections import deque
import json
from pathlib import Path
import sys

import pymupdf
from PIL import Image, ImageDraw

references, results = map(Path, sys.argv[1:])
color = (39, 182, 122)


def marker_box(image):
    mask = bytearray(1 if max(abs(a - b) for a, b in zip(pixel, color)) <= 3 else 0
                     for pixel in image.convert("RGB").getdata())
    w = image.width
    best, bounds = 0, None
    while (i := mask.find(1)) >= 0:
        mask[i] = 0
        pending = deque([i])
        x0 = x1 = i % w
        y0 = y1 = i // w
        area = 0
        while pending:
            i = pending.popleft()
            x, y = i % w, i // w
            x0, x1, y0, y1 = min(x0, x), max(x1, x), min(y0, y), max(y1, y)
            area += 1
            for j in (i-w, i+w, i-1 if x else -1, i+1 if x+1 < w else -1):
                if 0 <= j < len(mask) and mask[j]:
                    mask[j] = 0
                    pending.append(j)
        if area > best:
            best, bounds = area, (x0, y0, x1+1, y1+1)
    if best < 50:
        raise ValueError("Missing color marker")
    return bounds


columns = ["Office PDF", "Silurus", "office-view", "office-engine"]
sheet = Image.new("RGB", (1000, 410), "white")
draw = ImageDraw.Draw(sheet)
rows = []
for col, title in enumerate(columns):
    draw.text((col*250+8, 8), title, fill="black")
for row, fmt in enumerate(["docx", "xlsx", "pptx"]):
    for col, title in enumerate(columns):
        if col == 0:
            with pymupdf.open(references / f"{fmt}.pdf") as pdf:
                pix = pdf[0].get_pixmap(matrix=pymupdf.Matrix(1.5, 1.5))
                image = Image.frombytes("RGB", (pix.width, pix.height), pix.samples)
        else:
            image = Image.open(results / f"{title}-{fmt}.png").convert("RGB")
        box = marker_box(image)
        w, h = box[2]-box[0], box[3]-box[1]
        if col == 0:
            baseline = w/h
        rows.append(dict(format=fmt, engine=title, width=w, height=h,
                         aspectErrorPct=round(100*(w/h/baseline-1), 1)))
        crop = image.crop(box)
        crop.thumbnail((232, 84))
        point = (col*250+8, 46+row*122)
        draw.text((point[0], point[1]-15), f"{fmt.upper()}   {w} x {h}", fill="black")
        sheet.paste(crop, point)
sheet.save(results / "marker-comparison.png")
print(json.dumps(rows, indent=2))
