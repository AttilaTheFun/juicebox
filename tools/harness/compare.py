#!/usr/bin/env python3
# The container's simulator screens against a Mac VM's (refs.sh), screen by screen: the share of pixels that are the
# same, within 2 levels a channel, within 16; and a side-by-side picture of each (<shots>/<name>-side.jpg).
#   compare.py [refs directory, default /root/ref] [shots directory, default /root/shots]
# The Dynamic Island is left out: a freshly booted simulator draws it in a screenshot and another does not (on a Mac too).
import sys
import numpy as np
from PIL import Image
refs = sys.argv[1] if len(sys.argv) > 1 else "/root/ref"
shots = sys.argv[2] if len(sys.argv) > 2 else "/root/shots"
for name, ref in (("home", "home"), ("settings", "settings"), ("safari", "safari"), ("home2", "home")):
    try:
        a = Image.open(f"{refs}/{ref}.png").convert("RGB"); b = Image.open(f"{shots}/{name}.png").convert("RGB")
    except Exception as e:
        print(name, "missing:", e); continue
    if a.size != b.size:
        print(name, "sizes differ", a.size, b.size); continue
    x = np.asarray(a).astype(int); y = np.asarray(b).astype(int); d = np.abs(x - y).max(axis=2)
    h, w = d.shape
    island = (slice(int(h * 0.011), int(h * 0.065)), slice(int(w * 0.33), int(w * 0.67)))
    d[island] = 0
    print(f"{name}: identical {100 * (d == 0).mean():.1f}%  within 2 {100 * (d <= 2).mean():.1f}%  within 16 {100 * (d <= 16).mean():.1f}%  mean difference {d.mean():.1f}")
    side = Image.new("RGB", (w * 2 + 20, h), (128, 128, 128)); side.paste(a, (0, 0)); side.paste(b, (w + 20, 0))
    side.resize(((w * 2 + 20) // 3, h // 3), Image.LANCZOS).save(f"{shots}/{name}-side.jpg", quality=85)
