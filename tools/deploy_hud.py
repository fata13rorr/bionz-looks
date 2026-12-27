#!/usr/bin/env python3
"""
Host-side one-command deployer for bionz-looks Custom On-Screen HUD & Film Picker Menu
(and optional Creative Style watcher) over USB Service Mode (ma1co/Sony-PMCA-RE).

100% RAM-only / zero brick risk: only touches /tmp and live RAM; never writes to
/system, /usr, or /setting. Pull the battery (10 s) at any time to return to factory stock.

Example:
    sudo .pmca-venv/bin/python tools/deploy_hud.py --pmca-dir ../Sony-PMCA-RE
    sudo .pmca-venv/bin/python tools/deploy_hud.py --pmca-dir ../Sony-PMCA-RE --mode watch
    sudo .pmca-venv/bin/python tools/deploy_hud.py --pmca-dir ../Sony-PMCA-RE --stop
"""

from __future__ import annotations

import argparse
import plistlib
import subprocess
import sys
import time
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
REPO_DIR = TOOLS_DIR.parent
sys.path.insert(0, str(TOOLS_DIR))
import bringup  # noqa: E402


def unmount_sony_volumes() -> None:
    """On macOS, cleanly unmount Sony SD/PMHOME volumes so USB mode switching never leaves FAT/exFAT dirty."""
    if sys.platform != "darwin":
        return
    res = subprocess.run(["diskutil", "list", "-plist", "external"], capture_output=True)
    if res.returncode != 0:
        return
    try:
        data = plistlib.loads(res.stdout)
    except Exception:
        return
    for disk in data.get("WholeDisks", []):
        info = subprocess.run(["diskutil", "info", f"/dev/{disk}"], capture_output=True, text=True).stdout
        if any(k in info for k in ("DSC-RX100", "Sony", "PMHOME")):
            subprocess.run(["diskutil", "unmountDisk", f"/dev/{disk}"], capture_output=True)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Deploy bionz-looks HUD/watcher to RX100 II over USB.")
    ap.add_argument(
        "--pmca-dir",
        type=Path,
        default=REPO_DIR.parent / "Sony-PMCA-RE",
        help="Path to ma1co/Sony-PMCA-RE checkout (default: ../Sony-PMCA-RE)",
    )
    ap.add_argument(
        "--build-dir",
        type=Path,
        default=REPO_DIR / "build",
        help="Path to bionz-looks build directory (default: ./build)",
    )
    ap.add_argument(
        "--mode",
        choices=("hud", "watch"),
        default="hud",
        help="Daemon to start: 'hud' (Custom On-Screen HUD & 13-Look Picker, default) or 'watch' (Creative Style menu watcher)",
    )
    ap.add_argument(
        "--stop",
        action="store_true",
        help="Stop any running daemon and restore stock ISP registers, then exit",
    )
    ap.add_argument(
        "--skip-looks",
        action="store_true",
        help="Skip uploading build/LOOKS/slot_*.blook (use if already staged in /tmp/LOOKS or /mnt/LOOKS)",
    )
    args = ap.parse_args(argv)

    bin_path = args.build_dir / "rx100_isp_test"
    looks_dir = args.build_dir / "LOOKS"
    if not bin_path.exists():
        print(f"ERROR: {bin_path} not found. Run `make` first.", file=sys.stderr)
        return 1

    unmount_sony_volumes()
    with bringup.PmcaSenserAdapter(args.pmca_dir) as adapter:
        if args.stop:
            print("--- Stopping daemon & restoring stock ISP ---")
            print(adapter.runShellCommand("/tmp/rx100_isp_test stop 2>&1 || true"))
            return 0

        print("--- Stopping any previous daemon ---")
        print(adapter.runShellCommand("/tmp/rx100_isp_test stop 2>/dev/null || true"))

        print(f"--- Uploading {bin_path.name} ({bin_path.stat().st_size} bytes) ---")
        adapter.writeFile("/tmp/rx100_isp_test", bin_path.read_bytes())

        if not args.skip_looks and looks_dir.is_dir():
            blooks = sorted(looks_dir.glob("*.blook"))
            if blooks:
                print(f"--- Uploading {len(blooks)} film look presets to /tmp/LOOKS ---")
                adapter.runShellCommand("mkdir -p /tmp/LOOKS")
                for p in blooks:
                    adapter.writeFile(f"/tmp/LOOKS/{p.name}", p.read_bytes())

        print(f"--- Starting /tmp/rx100_isp_test {args.mode} ---")
        print(adapter.runShellCommand(f"chmod +x /tmp/rx100_isp_test && /tmp/rx100_isp_test {args.mode}"))
        time.sleep(0.8)

        log_path = "/tmp/bionz_hud.log" if args.mode == "hud" else "/tmp/bionz_watch.log"
        print(f"--- Live status ({log_path}) ---")
        print(adapter.runShellCommand(f"cat {log_path} 2>/dev/null; echo '=== PS ==='; ps | grep rx100_isp_test | grep -v grep"))

    time.sleep(1.5)
    unmount_sony_volumes()
    print("Done! Sony SD volumes cleanly unmounted — safe to unplug USB and shoot.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
