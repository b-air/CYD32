#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# SPDX-FileCopyrightText: 2026 CYD32 contributors
"""Fail if a tracked image carries EXIF/XMP/GPS or camera metadata.

usage: image-metadata-check.py [files...]   (default: all tracked files)
JPEG: any APP1 (Exif or XMP) or APP13 (IPTC) segment fails.
PNG: an eXIf chunk fails; tEXt/zTXt/iTXt chunks mentioning GPS, Exif or XMP fail.
WebP: an EXIF or XMP chunk fails. HEIC/HEIF/TIFF/DNG: always fail (not allowed).
Prints file names and the reason only. Stdlib only.
"""
import struct, subprocess, sys, zlib

FORBIDDEN_EXT = (".heic", ".heif", ".tif", ".tiff", ".dng")
TEXT_HINTS = (b"gps", b"exif", b"xmp", b"xml:com.adobe")


def jpeg(data):
    if not data.startswith(b"\xff\xd8"):
        return None
    p = 2
    while p + 4 <= len(data):
        if data[p] != 0xFF:
            return "corrupt JPEG segment"
        m = data[p + 1]
        if m in (0xD9, 0xDA):  # EOI / start of scan
            return None
        if 0xD0 <= m <= 0xD7 or m == 0x01:
            p += 2
            continue
        n = struct.unpack(">H", data[p + 2:p + 4])[0]
        if m == 0xE1:
            return "JPEG APP1 (Exif/XMP)"
        if m == 0xED:
            return "JPEG APP13 (IPTC)"
        p += 2 + n
    return None


def png(data):
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        return None
    p = 8
    while p + 8 <= len(data):
        n, t = struct.unpack(">I4s", data[p:p + 8])
        body = data[p + 8:p + 8 + n]
        if t == b"eXIf":
            return "PNG eXIf chunk"
        if t in (b"tEXt", b"zTXt", b"iTXt"):
            txt = body
            try:
                if t == b"zTXt":
                    k, rest = body.split(b"\0", 1)
                    txt = k + zlib.decompress(rest[1:])
                elif t == b"iTXt":
                    k, rest = body.split(b"\0", 1)
                    if rest[0]:
                        lang, rest2 = rest[2:].split(b"\0", 1)
                        tk, val = rest2.split(b"\0", 1)
                        txt = k + zlib.decompress(val)
            except Exception:
                return "PNG text chunk not decodable"
            if any(h in txt.lower() for h in TEXT_HINTS):
                return "PNG text chunk with GPS/Exif/XMP"
        p += 12 + n
    return None


def webp(data):
    if not (data[:4] == b"RIFF" and data[8:12] == b"WEBP"):
        return None
    p = 12
    while p + 8 <= len(data):
        t, n = data[p:p + 4], struct.unpack("<I", data[p + 4:p + 8])[0]
        if t in (b"EXIF", b"XMP "):
            return "WebP %s chunk" % t.decode().strip()
        p += 8 + n + (n & 1)
    return None


def check(path):
    low = path.lower()
    if low.endswith(FORBIDDEN_EXT):
        return "format not allowed (may carry EXIF/GPS)"
    if not low.endswith((".jpg", ".jpeg", ".png", ".webp")):
        return None
    with open(path, "rb") as f:
        data = f.read()
    return jpeg(data) or png(data) or webp(data)


def main(argv):
    files = argv or subprocess.run(["git", "ls-files", "-z"], check=True,
                                   capture_output=True).stdout.decode().split("\0")
    bad = [(f, r) for f in files if f and (r := check(f))]
    for f, r in bad:
        print("image-metadata: %s: %s" % (f, r))
    if bad:
        print("image-metadata: %d file(s) with metadata" % len(bad))
        return 1
    print("image-metadata: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
