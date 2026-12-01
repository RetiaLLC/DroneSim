#!/usr/bin/env python3
"""Make the picture DroneSim sends as analog video from any image file.

    python3 tools/picture.py image.jpg                 # the middle of the image, cut to 4:3
    python3 tools/picture.py image.jpg --centre 0.55   # the cut's middle, 0 left to 1 right
    python3 tools/picture.py --none                    # back to the built-in test card

Writes firmware/main/picture_local.h (240 by 144 points of grey) and picture_local.png
beside it to look at. Both are left out of git: do not commit
a picture that is not yours to publish. Build and flash afterwards. Needs ffmpeg.
"""
import argparse
import pathlib
import subprocess
import sys

W, H = 240, 144
here = pathlib.Path(__file__).resolve().parent.parent
header, preview = here / "firmware" / "main" / "picture_local.h", here / "picture_local.png"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", nargs="?")
    ap.add_argument("--centre", type=float, default=0.5)
    ap.add_argument("--none", action="store_true")
    a = ap.parse_args()
    if a.none:
        header.unlink(missing_ok=True)
        preview.unlink(missing_ok=True)
        return
    if not a.image:
        ap.error("give an image, or --none")
    # The screen is 4:3 and the picture's points are not square: cut to 4:3 first, then scale.
    cut = "crop=w='min(iw,ih*4/3)':h='min(ih,iw*3/4)':x='(iw-ow)*%f':y='(ih-oh)/2'" % a.centre
    vf = "%s,scale=%d:%d:flags=area,format=gray" % (cut, W, H)
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", a.image, "-vf", vf, "-frames:v", "1", "-f", "rawvideo", "-"],
                         check=True, capture_output=True).stdout
    if len(raw) != W * H:
        sys.exit("ffmpeg gave %d bytes, not %d" % (len(raw), W * H))
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "gray", "-s", "%dx%d" % (W, H), "-i", "-",
                    "-vf", "scale=576:432:flags=neighbor", str(preview)], input=raw, check=True)
    rows = [",".join(str(b) for b in raw[y * W:(y + 1) * W]) for y in range(H)]
    header.write_text("/* Made by tools/picture.py from %s: do not edit, do not commit. */\n"
                      "static const unsigned char PICTURE_LOCAL[%d] = {\n%s};\n" % (pathlib.Path(a.image).name, W * H, ",\n".join(rows)))
    print("wrote", header, "and", preview)


if __name__ == "__main__":
    main()
