#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
"""Turn photos into raw NV21 frames for tools/arcfi_tool.

    jpg_to_nv21.py photo.jpg outdir --width 640 --height 480 --augment 24

The photo is fitted (centre crop) to WxH and written as <name>_NN.nv21. With
--augment N, N slightly different frames are produced (shift, scale, brightness)
because the SDK's enrollment wants ~21 distinct frames, not one repeated.

These are *approximations* of sensor frames (JPEG, BT.601 full range). They are
fine for exercising the ABI and the enroll/recognise state machine, not for
judging real-world accuracy.
"""
import argparse
import os
import random

from PIL import Image, ImageEnhance


def to_nv21(img: Image.Image) -> bytes:
    w, h = img.size
    ycc = img.convert("YCbCr")
    y = ycc.getchannel("Y").tobytes()
    cb = ycc.getchannel("Cb").resize((w // 2, h // 2), Image.BOX).tobytes()
    cr = ycc.getchannel("Cr").resize((w // 2, h // 2), Image.BOX).tobytes()
    vu = bytearray(len(cb) * 2)
    vu[0::2] = cr  # NV21: V first
    vu[1::2] = cb
    return y + bytes(vu)


def fit(img: Image.Image, w: int, h: int, scale=1.0, dx=0.0, dy=0.0) -> Image.Image:
    iw, ih = img.size
    target = w / h
    cw, ch = (ih * target, ih) if iw / ih > target else (iw, iw / target)
    cw, ch = cw / scale, ch / scale
    cx = iw / 2 + dx * (iw - cw) / 2
    cy = ih / 2 + dy * (ih - ch) / 2
    box = (cx - cw / 2, cy - ch / 2, cx + cw / 2, cy + ch / 2)
    return img.crop(tuple(int(round(v)) for v in box)).resize((w, h), Image.LANCZOS)


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("images", nargs="+")
    p.add_argument("outdir")
    p.add_argument("--width", type=int, default=640)
    p.add_argument("--height", type=int, default=480)
    p.add_argument("--augment", type=int, default=1)
    a = p.parse_args()
    if a.width % 2 or a.height % 2:
        p.error("width and height must be even")
    os.makedirs(a.outdir, exist_ok=True)
    rnd = random.Random(1234)
    for path in a.images:
        base = os.path.splitext(os.path.basename(path))[0]
        src = Image.open(path).convert("RGB")
        for i in range(a.augment):
            if a.augment == 1:
                frame = fit(src, a.width, a.height)
            else:
                frame = fit(src, a.width, a.height, scale=1 + rnd.uniform(0, 0.12),
                            dx=rnd.uniform(-1, 1), dy=rnd.uniform(-1, 1))
                frame = ImageEnhance.Brightness(frame).enhance(rnd.uniform(0.9, 1.1))
            out = os.path.join(a.outdir, f"{base}_{i:02d}.nv21")
            with open(out, "wb") as f:
                f.write(to_nv21(frame))
    print(f"wrote frames to {a.outdir}")


if __name__ == "__main__":
    main()
