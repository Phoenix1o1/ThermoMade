"""UI preview: convert the PPM frames written by ui_preview into 2x PNGs (build.sh)."""
import glob
import os
import sys

from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
for p in sorted(glob.glob(os.path.join(src, "*.ppm"))):
    im = Image.open(p).resize((640, 480), Image.NEAREST)
    im.save(os.path.join(dst, os.path.basename(p)[:-4] + ".png"))
print("PNG files in", dst)
