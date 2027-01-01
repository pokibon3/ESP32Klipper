#!/usr/bin/env python3
"""Prepares the files of the plotter's storage partition (FAT, /data):

    www/      Mainsail (text files gzip-compressed, served as-is) and the
              pages given with --page (penplot.html)
    config/   printer.cfg
    gcodes/   gcodes/{square,circle_test,akbrobot_card}.gcode (and files
              given with --gcode)

    python3 tools/make_plotter_fs.py [--mainsail build/mainsail]
        [--config config/skr_pico_corexy_penplotter.cfg] [--out build/plotter_fs]
        [--no-www] [--full] [--gcode FILE ...] [--page FILE ...]

Mainsail's parts a pen plotter never shows (webcam streamers, the bed
mesh height map, a theme's background picture; about 0.8 MB) are left out
unless --full is given.  Mainsail loads them only when such a page is
opened.  The G-code viewer stays.

CYD (screen + microSD, no WiFi): --no-www.  The G-code files are used
when no microSD card is inserted.

Then build apps/plotter with PLOTTER_FLASH_FS=1 in the environment to
flash the image together with the firmware (this replaces the files on
the board, including uploads and Mainsail settings).
"""
import argparse
import gzip
import os
import shutil
import sys

TEXT = (".html", ".js", ".css", ".svg", ".json", ".webmanifest", ".txt",
        ".map", ".mjs")

# Left out without --full: file name prefixes (assets/<name>-<hash>.*) and
# paths under www/
DROP_PREFIXES = ("Heightmap-", "Hlsstreamer-", "HtmlIframe-", "HtmlVideo-",
                 "JanusStreamer-", "JMuxerStream-", "Mjpegstreamer-",
                 "MjpegstreamerAdaptive-", "mjpegstreamer.worker-",
                 "Uv4lMjpeg-", "WebcamNozzleCrosshair-",
                 "WebrtcCameraStreamer-", "WebrtcGo2rtc-", "WebrtcMediaMTX-")
DROP_PATHS = ("img/themes/sidebarBackground-vzbot.png",)

# From gcodes/: the small examples only, so that the image fits the 4 MB
# boards' partition
BUILTIN_GCODES = ("akbrobot_card.gcode", "circle_test.gcode", "square.gcode")


def dropped(rel_dir, name):
    path = name if rel_dir == "." else rel_dir + "/" + name
    return path in DROP_PATHS or (rel_dir == "assets"
                                  and name.startswith(DROP_PREFIXES))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mainsail", default="build/mainsail")
    ap.add_argument("--config", default="config/skr_pico_corexy_penplotter.cfg")
    ap.add_argument("--out", default="build/plotter_fs")
    ap.add_argument("--no-www", action="store_true",
                    help="without Mainsail (CYD: no WiFi)")
    ap.add_argument("--full", action="store_true",
                    help="all of Mainsail (webcams, height map, ...)")
    ap.add_argument("--gcode", action="append", default=[],
                    help="extra G-code file for gcodes/")
    ap.add_argument("--page", action="append", default=[],
                    help="extra web page for www/, beside Mainsail "
                         "(penplot.html)")
    a = ap.parse_args()
    if a.page and a.no_www:
        ap.error("--page needs www/ (not with --no-www)")
    for p in a.page:
        if not os.path.isfile(p):
            ap.error("--page %s: no such file" % p)
        if os.path.basename(p).lower() == "index.html":
            ap.error("--page %s: index.html is Mainsail's own page" % p)
    if os.path.exists(a.out):
        shutil.rmtree(a.out)
    for d in ("www", "config", "gcodes"):
        os.makedirs(os.path.join(a.out, d))
    shutil.copy(a.config, os.path.join(a.out, "config", "printer.cfg"))
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "..", "gcodes")
    gcodes = [os.path.join(src, f) for f in BUILTIN_GCODES] + a.gcode
    for g in gcodes:
        shutil.copy(g, os.path.join(a.out, "gcodes", os.path.basename(g)))
    total = left_out = 0
    if a.no_www:
        pass
    elif not os.path.isdir(a.mainsail):
        print("no Mainsail in %s: image without www/" % a.mainsail)
    else:
        for root, dirs, files in os.walk(a.mainsail):
            rel = os.path.relpath(root, a.mainsail)
            dst_dir = os.path.join(a.out, "www", rel) if rel != "." else \
                os.path.join(a.out, "www")
            os.makedirs(dst_dir, exist_ok=True)
            names = set(files)
            for f in files:
                src = os.path.join(root, f)
                if not a.full and dropped(rel, f):
                    left_out += os.path.getsize(src)
                    continue
                if f.endswith(".gz") and f[:-3] in names:
                    continue  # use our own compression of the original
                if f.lower().endswith(TEXT) and f != "config.json":
                    dst = os.path.join(dst_dir, f + ".gz")
                    with open(src, "rb") as fi, \
                            gzip.GzipFile(dst, "wb", mtime=0) as fo:
                        fo.write(fi.read())
                else:
                    dst = os.path.join(dst_dir, f)
                    shutil.copy(src, dst)
                total += os.path.getsize(dst)
    # Not compressed: the server prefers <name>.gz, which would hide a newer
    # page uploaded later (root=www)
    for p in a.page:
        dst = os.path.join(a.out, "www", os.path.basename(p))
        shutil.copyfile(p, dst)
        total += os.path.getsize(dst)
        print("page: %s" % os.path.basename(p))
    print("%s: www %.1f MB%s" % (a.out, total / 1e6,
                                  " (left out %.1f MB before compression)"
                                  % (left_out / 1e6) if left_out else ""))


if __name__ == "__main__":
    sys.exit(main())
