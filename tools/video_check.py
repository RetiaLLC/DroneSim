#!/usr/bin/env python3
"""Look at what an analog video receiver shows, through a USB video grabber,
and say how much of DroneSim's picture is in it.

    python3 tools/video_check.py --list                 # the video devices this computer has
    python3 tools/video_check.py --device 2             # grab, save, compare with picture_local.png
    python3 tools/video_check.py --device 2 --out captures/try3.png

It takes one frame after --skip seconds, saves it, and compares it with the
reference at 240 by 144 points of grey: the correlation, tried over shifts of
up to 12 points each way. Near +1: the picture. Near -1: the picture with
black and white exchanged (the modulation is the wrong way round). Near 0: no
picture. It also gives the frame's contrast, which is near nothing for a
blank or blue "no signal" screen. macOS (ffmpeg with avfoundation) only.
"""
import argparse
import pathlib
import subprocess
import sys

W, H, SHIFT = 240, 144, 12
here = pathlib.Path(__file__).resolve().parent.parent


def grey(args, data=None):
    out = subprocess.run(["ffmpeg", "-v", "error"] + args + ["-vf", "scale=%d:%d:flags=area,format=gray" % (W, H),
                                                             "-frames:v", "1", "-f", "rawvideo", "-"],
                         input=data, capture_output=True)
    if out.returncode or len(out.stdout) != W * H:
        sys.exit("ffmpeg: %s" % (out.stderr.decode(errors="replace").strip() or "no frame"))
    return out.stdout


def correlate(a, b, dx, dy):
    """Pearson correlation of a against b moved by (dx, dy), over the part both have."""
    x0, x1, y0, y1 = max(0, dx), min(W, W + dx), max(0, dy), min(H, H + dy)
    n = sa = sb = saa = sbb = sab = 0
    for y in range(y0, y1, 2):
        ra, rb = a[y * W + x0:y * W + x1:2], b[(y - dy) * W + x0 - dx:(y - dy) * W + x1 - dx:2]
        n += len(ra)
        sa += sum(ra)
        sb += sum(rb)
        saa += sum(v * v for v in ra)
        sbb += sum(v * v for v in rb)
        sab += sum(p * q for p, q in zip(ra, rb))
    va, vb = saa - sa * sa / n, sbb - sb * sb / n
    return (sab - sa * sb / n) / (va * vb) ** 0.5 if va > 0 and vb > 0 else 0.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--device", help="the device's number or name, from --list")
    ap.add_argument("--reference", default=str(here / "picture_local.png"))
    ap.add_argument("--out", default=str(here / "captures" / "last.png"))
    ap.add_argument("--skip", type=float, default=1.5, help="seconds to let the grabber settle")
    ap.add_argument("--rate", default="30", help="frame rate to ask the grabber for")
    a = ap.parse_args()
    if a.list:
        r = subprocess.run(["ffmpeg", "-hide_banner", "-f", "avfoundation", "-list_devices", "true", "-i", ""], capture_output=True)
        print("\n".join(l.split("] ", 1)[-1] for l in r.stderr.decode(errors="replace").splitlines() if "] [" in l or "devices:" in l))
        return
    if a.device is None:
        ap.error("give --device, or --list")
    out = pathlib.Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    r = subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "avfoundation", "-framerate", a.rate, "-i", "%s:none" % a.device,
                        "-ss", str(a.skip), "-frames:v", "1", str(out)], capture_output=True)
    if r.returncode or not out.exists():
        sys.exit("no frame from device %s: %s" % (a.device, r.stderr.decode(errors="replace").strip()[-400:]))
    got, ref = grey(["-i", str(out)]), grey(["-i", a.reference])
    mean = sum(got) / len(got)
    contrast = (sum((v - mean) ** 2 for v in got) / len(got)) ** 0.5
    best = max(((correlate(got, ref, dx, dy), dx, dy) for dx in range(-SHIFT, SHIFT + 1, 2) for dy in range(-SHIFT, SHIFT + 1, 2)),
               key=lambda t: abs(t[0]))
    verdict = "PICTURE" if best[0] > 0.6 else "PICTURE, BLACK AND WHITE EXCHANGED" if best[0] < -0.6 else \
        "something of it" if abs(best[0]) > 0.3 else "no picture"
    print("saved %s\nmean %.0f  contrast %.1f  correlation %+.2f at shift (%d, %d): %s" % (out, mean, contrast, best[0], best[1], best[2], verdict))


if __name__ == "__main__":
    main()
