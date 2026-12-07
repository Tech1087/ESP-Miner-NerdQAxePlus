#!/usr/bin/env python3
"""Gzip the static web UI for the SPIFFS image.

The HTTP file handler only serves "<path>.gz" with Content-Encoding: gzip,
so every file in http_server/www/ becomes <name>.gz in the output folder.
Output is deterministic (mtime 0) so unchanged sources give an identical www.bin.

usage: gzip_www.py <src_dir> <out_dir> <stamp_file>
"""
import gzip
import shutil
import sys
from pathlib import Path


def main() -> int:
    src, out, stamp = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    if out.exists():
        shutil.rmtree(out)  # files removed from www/ must not linger in the image
    total_in = total_out = 0
    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel = f.relative_to(src)
        if rel.name.startswith("."):
            continue
        dst = out / (str(rel) + ".gz")
        dst.parent.mkdir(parents=True, exist_ok=True)
        data = f.read_bytes()
        with open(dst, "wb") as fh, gzip.GzipFile(filename="", mode="wb", fileobj=fh, compresslevel=9, mtime=0) as gz:
            gz.write(data)
        total_in += len(data)
        total_out += dst.stat().st_size
        if len("/" + str(rel) + ".gz") > 60:
            print(f"warning: {rel} is close to the SPIFFS object name limit", file=sys.stderr)
    print(f"www: {total_in} bytes -> {total_out} bytes gzipped")
    stamp.write_text("ok\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
