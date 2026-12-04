# A surface dump of iokitd (surface-<id>-f<format>-<w>x<h>-r<row>.raw) as a picture: RGBA16Float (values taken as
# display-encoded, clipped to 0..1) or BGRA8.   surface-picture.py <raw> <picture> [width] [JPEG quality]
import sys, re, numpy as np
from PIL import Image
src, dst = sys.argv[1], sys.argv[2]
m = re.search(r"-(\d+)x(\d+)-r(\d+)\.raw$", src); w, h, row = map(int, m.groups())
d = open(src, "rb").read()
if row >= w * 8:
    a = np.frombuffer(d, dtype=np.float16).reshape(h, row // 8, 4)[:, :w, :3].astype(np.float32)
    im = Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8), "RGB")
else:
    im = Image.frombuffer("RGBA", (w, h), d, "raw", "BGRA", row, 1).convert("RGB")
if len(sys.argv) > 3: im = im.resize((int(sys.argv[3]), int(sys.argv[3]) * h // w), Image.LANCZOS)
im.save(dst, quality=int(sys.argv[4]) if len(sys.argv) > 4 else 85)
