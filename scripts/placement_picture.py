#!/usr/bin/env python3
"""Draw docs/images/placement_marks.png: where pin 1, the cathode or the minus side of every part has to be.

Needs KiCad 9 (pcbnew and kicad-cli) and Pillow. Run it again after a layout change. The dots come from the board file."""
import pathlib
import re
import subprocess
import tempfile

import pcbnew
from PIL import Image, ImageDraw, ImageFont

ROOT = pathlib.Path(__file__).resolve().parent.parent
PCB = ROOT / "hardware" / "v1.2.kicad_pcb"
SIZE = 2400
mm = pcbnew.ToMM


def main():
    board = pcbnew.LoadBoard(str(PCB))
    with tempfile.TemporaryDirectory() as t:
        out = pathlib.Path(t) / "top.png"
        subprocess.run(["kicad-cli", "pcb", "render", "--side", "top", "-w", str(SIZE), "--height", str(SIZE), "-o", str(out), str(PCB)],
                       check=True, capture_output=True)
        img = Image.open(out).convert("RGB")
    box = img.point(lambda v: 255 if v > 25 else 0).convert("L").getbbox()
    edge = [d for d in board.GetDrawings() if d.GetLayer() == pcbnew.Edge_Cuts]
    left = min(mm(min(d.GetStart().x, d.GetEnd().x)) for d in edge)
    right = max(mm(max(d.GetStart().x, d.GetEnd().x)) for d in edge)
    top = min(mm(min(d.GetStart().y, d.GetEnd().y)) for d in edge)
    k = (box[2] - box[0]) / (right - left)

    def px(p):
        return box[0] + (mm(p.x) - left) * k, box[1] + (mm(p.y) - top) * k

    draw = ImageDraw.Draw(img)
    font = ImageFont.load_default(size=27)
    dots = []
    for f in board.GetFootprints():
        ref = f.GetReference()
        text = {"D13": "D13 EMPTY", "D14": "D14 EMPTY", "C1": "C1 minus below"}.get(ref, ref)
        if ref in ("D13", "D14"):  # one below the other, the two lie close together
            x, y = px(f.GetPosition())
            draw.text((x, y + (45 if ref == "D13" else 78)), text, font=font, fill="cyan", anchor="mm", stroke_width=4, stroke_fill="black")
            continue
        if ref in ("D1", "D3", "U2") or not re.fullmatch(r"(D|LED|U|Q|K)\d+|C1", ref):
            continue
        pad = next(p for p in f.Pads() if p.GetNumber() == ("2" if ref == "C1" else "1"))
        dots.append((ref, *px(pad.GetPosition())))
        draw.text(px(f.GetBoundingBox(False).GetCenter()), text, font=font, fill="white", anchor="mm", stroke_width=4, stroke_fill="black")
    for _, x, y in dots:  # last, so that no name hides a dot
        draw.ellipse([x - 11, y - 11, x + 11, y + 11], fill=(255, 0, 200), outline="white", width=3)
    img = img.crop((box[0] - 20, box[1] - 20, box[2] + 20, box[3] + 20)).quantize(128)
    img.save(ROOT / "docs" / "images" / "placement_marks.png", optimize=True)
    print(len(dots), "parts marked")


if __name__ == "__main__":
    main()
