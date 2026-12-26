#!/usr/bin/env python3
"""Fetch, verify, and carve official Sony DSC-RX100 II v1.10 firmware from Sony's CDN.

Proprietary Sony firmware binaries are intentionally never committed to this
repository. This script downloads the official Windows updater directly from
Sony, verifies its SHA-256 checksum, and carves the uncompressed UFU payload
(`FirmwareData.dat`) ready for `ma1co/fwtool.py` or `Sony-PMCA-RE`.
"""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import sys
import urllib.request

OFFICIAL_URL = "https://di.update.sony.net/IMT/Update_DSCRX100M2V110.exe"
EXPECTED_SHA256 = "0621fe4cce53c80497fbae3647ed6da1b621c9b12d6c423a4100f3271d630e5f"
UFU_OFFSET = 0x80246
UFU_MAGIC = b"\x89UFU\r\n\x1a\n"


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def carve_firmware_dat(exe_path: pathlib.Path, dat_path: pathlib.Path) -> int:
    with open(exe_path, "rb") as src:
        src.seek(UFU_OFFSET)
        magic = src.read(len(UFU_MAGIC))
        if magic != UFU_MAGIC:
            raise ValueError(f"Expected UFU magic at {UFU_OFFSET:#x}, got {magic!r}")
        src.seek(UFU_OFFSET)
        dat_path.parent.mkdir(parents=True, exist_ok=True)
        written = 0
        with open(dat_path, "wb") as dst:
            for chunk in iter(lambda: src.read(1 << 20), b""):
                dst.write(chunk)
                written += len(chunk)
    return written


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Download official Sony DSC-RX100M2 v1.10 firmware and carve FirmwareData.dat"
    )
    ap.add_argument("-o", "--outdir", type=pathlib.Path, default=pathlib.Path("firmware_v110"))
    ap.add_argument("--skip-download", action="store_true", help="Use an already-downloaded .exe in --outdir")
    args = ap.parse_args()

    args.outdir.mkdir(parents=True, exist_ok=True)
    exe_path = args.outdir / "Update_DSCRX100M2V110.exe"
    dat_path = args.outdir / "FirmwareData.dat"

    if not args.skip_download:
        print(f"Downloading {OFFICIAL_URL} -> {exe_path} ...")
        urllib.request.urlretrieve(OFFICIAL_URL, exe_path)

    if not exe_path.is_file():
        print(f"ERROR: {exe_path} not found", file=sys.stderr)
        return 1

    digest = sha256_file(exe_path)
    if digest != EXPECTED_SHA256:
        print(f"ERROR: SHA-256 mismatch!\n  got:  {digest}\n  want: {EXPECTED_SHA256}", file=sys.stderr)
        return 2
    print(f"SHA-256 OK: {digest}")

    written = carve_firmware_dat(exe_path, dat_path)
    print(f"Carved {dat_path} ({written} bytes, UFU offset {UFU_OFFSET:#x})")
    print("Next: unpack with ma1co/fwtool.py (`python3 fwtool.py unpack -f FirmwareData.dat -o unpacked`)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
