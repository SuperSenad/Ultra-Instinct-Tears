#!/usr/bin/env python3
"""[UIT 0597] The three map pictures from map-night.svg and map-lit.svg (needs rsvg-convert, numpy and Pillow). The fade from the
left is in the pictures, so the launcher draws them as they are, with no see-through drawing."""
import io, pathlib, subprocess
import numpy as np
from PIL import Image
SRC = pathlib.Path(__file__).resolve().parent
BG = np.array([6, 20, 27], float)


def make(svg, name, left, right):
    png = subprocess.run(['rsvg-convert', '-w', '1920', '-h', '1200', '-b', '#06141b', str(SRC / svg)], capture_output=True, check=True).stdout
    a = np.asarray(Image.open(io.BytesIO(png)).convert('RGB'), float)
    k = np.clip(np.linspace(left, right, a.shape[1]), 0, 1)[None, :, None]
    out = Image.fromarray((BG + (a - BG) * k + 0.5).astype(np.uint8))
    out.quantize(64, dither=Image.Dither.NONE).save(SRC.parent / name, optimize=True)


make('map-night.svg', 'map-night.png', 0.2, 1.15)    # Play
make('map-night.svg', 'map-page.png', 0.18, 0.5)     # the pages with small text
make('map-lit.svg', 'map-lit.png', 0.75, 0.75)       # the installer, where it has been built
