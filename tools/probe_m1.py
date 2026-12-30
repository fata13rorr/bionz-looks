#!/usr/bin/env python3
"""Read-only first-contact probe for an original DSC-RX100 (M1) over USB service mode.

The upstream bionz-looks build targets DSC-RX100M2.  This probe deliberately avoids
all of its hard-coded M2 DDR/MMIO validators: it only reads memory and files, and
saves the evidence needed to build an M1-specific target.

Run with the PMCA dependencies available and permission to claim the camera's USB
interface (normally via ``sudo``):

    sudo .pmca-venv/bin/python tools/probe_m1.py --pmca-dir ../Sony-PMCA-RE
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys
import time
from typing import Iterable

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
REPO_DIR = TOOLS_DIR.parent
sys.path.insert(0, str(TOOLS_DIR))

import bringup  # noqa: E402
from deploy_hud import unmount_sony_volumes  # noqa: E402


M1_AVCAM_VA_BASE = 0xC3431000
M1_AVCAM_DEFAULT_PA = 0x83431000
M1_MEMMAP_LO = 0x82D00000
M1_MEMMAP_HI = 0x83E00000
M1_AVCAM_DUMP_SIZE = 0x640000


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def write_bytes(path: pathlib.Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def has_oril_at(cam, pa: int) -> bool:
    try:
        return cam.readMemory(pa, 8)[4:8] == b"ORIL"
    except Exception:
        return False


def find_avcam(cam) -> int | None:
    """Check the direct VA-0x40000000 mapping, then scan memrsv pages."""
    if has_oril_at(cam, M1_AVCAM_DEFAULT_PA):
        return M1_AVCAM_DEFAULT_PA
    for pa in range(M1_MEMMAP_LO, M1_MEMMAP_HI, 0x1000):
        if has_oril_at(cam, pa):
            return pa
    return None


def run(cam, commands: Iterable[str]) -> dict[str, str]:
    results: dict[str, str] = {}
    for cmd in commands:
        print(f"\n$ {cmd}", flush=True)
        try:
            text = cam.runShellCommand(cmd)
        except Exception as exc:
            text = f"ERROR: {type(exc).__name__}: {exc}"
        results[cmd] = text
        print(text, flush=True)
    return results


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--pmca-dir",
        type=pathlib.Path,
        default=REPO_DIR.parent / "Sony-PMCA-RE",
    )
    ap.add_argument(
        "--out-dir",
        type=pathlib.Path,
        default=REPO_DIR.parent / "dumps" / "rx100_m1_probe",
    )
    ap.add_argument("--skip-dump", action="store_true")
    args = ap.parse_args(argv)

    args.out_dir.mkdir(parents=True, exist_ok=True)
    summary: dict = {
        "started_at": time.strftime("%Y-%m-%d %H:%M:%S"),
        "assumed_m1_va_base": hex(M1_AVCAM_VA_BASE),
    }

    unmount_sony_volumes()
    print("Connecting to camera (switching to USB service mode)...", flush=True)
    with bringup.PmcaSenserAdapter(args.pmca_dir, check_hasp=False) as cam:
        commands = [
            "uname -a; cat /proc/version",
            "id; cat /setting/kemco.txt 2>/dev/null; echo ---; ls -la /setting 2>/dev/null | head -40",
            "echo --- iomem; cat /proc/iomem 2>/dev/null | head -60; echo --- mounts; mount",
            "echo --- ps; ps | head -40; echo --- im; pgrep -a im.elf 2>/dev/null; pgrep im.elf 2>/dev/null",
            "for p in $(pgrep im.elf 2>/dev/null); do echo ---maps-$p; cat /proc/$p/maps | grep -E 'libObj|dev/stream|im.elf|heap'; done",
            "ls -l /usr/bin/im.elf /usr/bin/bk.elf /usr/lib/libObj.so 2>&1; "
            "ls -ld /tmp /mnt /mnt/LOOKS 2>&1; "
            "cat /proc/meminfo | head -20; "
            "echo --- cmdline; tr '\\0' ' ' < /proc/1/cmdline; echo",
        ]
        summary["shell"] = run(cam, commands)
        (args.out_dir / "shell.txt").write_text(
            "\n\n".join(f"$ {c}\n{o}" for c, o in summary["shell"].items())
        )

        print("\nFinding ORIL av-cam image in memrsv...", flush=True)
        avcam_pa = find_avcam(cam)
        summary["avcam_pa"] = hex(avcam_pa) if avcam_pa is not None else None
        print(f"avcam_pa={summary['avcam_pa']}", flush=True)
        if avcam_pa is None:
            (args.out_dir / "summary.json").write_text(json.dumps(summary, indent=2))
            print("ERROR: no ORIL image found in the scanned memrsv range", file=sys.stderr)
            return 2

        header = cam.readMemory(avcam_pa, 0x400)
        write_bytes(args.out_dir / "avcam_header.bin", header)
        summary["avcam_header_sha256"] = sha256(header)
        print(
            "header:",
            header[:64].hex(" "),
            "\nraw strings:",
            repr(header[:64]),
            flush=True,
        )

        if not args.skip_dump:
            print(f"Dumping {M1_AVCAM_DUMP_SIZE:#x} bytes from {avcam_pa:#x}...", flush=True)
            started = time.time()
            h = hashlib.sha256()
            out_path = args.out_dir / "avcam_v100_dump.bin"
            with out_path.open("wb") as f:
                total = 0
                while total < M1_AVCAM_DUMP_SIZE:
                    n = min(0x10000, M1_AVCAM_DUMP_SIZE - total)
                    chunk = cam.readMemory(avcam_pa + total, n)
                    if len(chunk) != n:
                        raise RuntimeError(
                            f"short RAM read at {avcam_pa + total:#x}: {len(chunk)} != {n}"
                        )
                    f.write(chunk)
                    h.update(chunk)
                    total += n
                    if total % 0x100000 == 0:
                        print(f"  {total:#x}/{M1_AVCAM_DUMP_SIZE:#x}", flush=True)
            summary["avcam_dump"] = {
                "path": str(out_path),
                "size": M1_AVCAM_DUMP_SIZE,
                "sha256": h.hexdigest(),
                "seconds": round(time.time() - started, 2),
            }
            print(f"Dump saved: {out_path} ({summary['avcam_dump']['sha256']})", flush=True)

        for local_name, remote_path in [
            ("im.elf", "/usr/bin/im.elf"),
            ("libObj.so", "/usr/lib/libObj.so"),
            ("bk.elf", "/usr/bin/bk.elf"),
        ]:
            try:
                data = cam.readFile(remote_path)
                write_bytes(args.out_dir / local_name, data)
                print(f"read {remote_path}: {len(data)} bytes sha256={sha256(data)}", flush=True)
                summary.setdefault("files", {})[remote_path] = {
                    "name": local_name,
                    "size": len(data),
                    "sha256": sha256(data),
                }
            except Exception as exc:
                print(f"could not read {remote_path}: {type(exc).__name__}: {exc}", flush=True)

        for remote_name, local_name in [
            ("/setting/kemco.txt", "kemco.txt"),
            ("/tmp/rx100_stock_isp.bin", "existing_stock_isp.bin"),
        ]:
            try:
                data = cam.readFile(remote_name)
                write_bytes(args.out_dir / local_name, data)
                summary.setdefault("files", {})[remote_name] = {
                    "name": local_name,
                    "size": len(data),
                    "sha256": sha256(data),
                }
                print(f"read {remote_name}: {len(data)} bytes", flush=True)
            except Exception as exc:
                print(f"read {remote_name} skipped: {exc}", flush=True)

    summary["finished_at"] = time.strftime("%Y-%m-%d %H:%M:%S")
    (args.out_dir / "summary.json").write_text(json.dumps(summary, indent=2))
    print(f"\nProbe complete. Evidence in {args.out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
