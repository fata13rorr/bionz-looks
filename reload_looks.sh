#!/usr/bin/env bash
# One-command Linux reload of bionz-looks (HUD + all 21 .blook presets).
# Default target: original DSC-RX100 M1, firmware v1.10.
#
# Usage:
#   ./reload_looks.sh                         # M1 v1.10 (rx100m1_v110)
#   ./reload_looks.sh rx100m1                 # M1 v1.00
#   ./reload_looks.sh rx100m2                 # RX100 II
#   ./reload_looks.sh rx100m1_v110 --skip-looks

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
cd -- "$ROOT"

usage() {
    sed -n '2,9p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

if [[ ${1:-} == "-h" || ${1:-} == "--help" ]]; then
    usage
    exit 0
fi

TARGET="${BIONZ_TARGET:-rx100m1_v110}"
if [[ $# -gt 0 && "$1" != -* ]]; then
    TARGET="$1"
    shift
fi

case "$TARGET" in
    rx100m1|rx100m1_v110|rx100m2) ;;
    *) echo "Unknown target: $TARGET (use rx100m1, rx100m1_v110, or rx100m2)" >&2; exit 2 ;;
esac

if [[ "$(uname -s)" != "Linux" ]]; then
    echo "This reloader is for Linux. Use tools/deploy_hud.py directly on other systems." >&2
    exit 1
fi

need_cmd() {
    command -v "$1" >/dev/null 2>&1 || {
        echo "Missing required command: $1" >&2
        exit 1
    }
}

need_cmd python3
need_cmd make

# Locate (or clone) Sony-PMCA-RE.
PMCA_DIR="${PMCA_DIR:-$ROOT/../Sony-PMCA-RE}"
if [[ ! -d "$PMCA_DIR" ]]; then
    need_cmd git
    echo "==> Cloning Sony-PMCA-RE into $PMCA_DIR"
    git clone --depth 1 https://github.com/ma1co/Sony-PMCA-RE.git "$PMCA_DIR"
fi
PMCA_DIR="$(cd -- "$PMCA_DIR" && pwd -P)"

# Reuse an existing PMCA venv if one is present; otherwise create one.
VENV_DIR="${BIONZ_VENV:-}"
if [[ -n "$VENV_DIR" ]]; then
    if [[ ! -x "$VENV_DIR/bin/python" ]]; then
        echo "BIONZ_VENV=$VENV_DIR does not contain bin/python" >&2
        exit 1
    fi
else
    for cand in "$ROOT/../.pmca-venv" "$HOME/.pmca-venv" "$HOME/m1venv" "$ROOT/.venv" "$ROOT/../.venv"; do
        if [[ -x "$cand/bin/python" ]] && "$cand/bin/python" -c 'import usb' >/dev/null 2>&1; then
            VENV_DIR="$cand"
            break
        fi
    done
    if [[ -z "$VENV_DIR" ]]; then
        VENV_DIR="$ROOT/../.pmca-venv"
    fi
fi

if [[ ! -x "$VENV_DIR/bin/python" ]]; then
    echo "==> Creating Python venv at $VENV_DIR"
    python3 -m venv "$VENV_DIR" || {
        echo "Could not create a venv. On Debian/Ubuntu install python3-venv first." >&2
        exit 1
    }
fi

if ! "$VENV_DIR/bin/python" -c 'import usb' >/dev/null 2>&1; then
    echo "==> Installing Sony-PMCA-RE Python dependencies"
    "$VENV_DIR/bin/python" -m pip install --disable-pip-version-check \
        -r "$PMCA_DIR/requirements.txt" pyusb
fi

# Build the selected target. Use PATH zig, or the repo-local toolchain if present.
ZIG_BIN="${ZIG:-}"
if [[ -z "$ZIG_BIN" ]] && command -v zig >/dev/null 2>&1; then
    ZIG_BIN="$(command -v zig)"
fi
for cand in "$ROOT/.toolchains/zig-0.14.1/zig" "$ROOT/../.toolchains/zig-0.14.1/zig"; do
    if [[ -z "$ZIG_BIN" && -x "$cand" ]]; then ZIG_BIN="$cand"; break; fi
done
if [[ -z "$ZIG_BIN" ]]; then
    echo "Zig 0.14.x was not found. Install zig or set ZIG=/path/to/zig." >&2
    exit 1
fi

echo "==> Building $TARGET"
ZIG="$ZIG_BIN" \
ZIG_GLOBAL_CACHE_DIR="$ROOT/.zig-cache-global" \
ZIG_LOCAL_CACHE_DIR="$ROOT/.zig-cache-local" \
make TARGET="$TARGET"

# Give a useful early message if the camera is not visible to libusb.
if command -v lsusb >/dev/null 2>&1; then
    usb="$(lsusb | grep ' ID 054c:' || true)"
    if [[ -z "$usb" ]]; then
        echo >&2
        echo "No Sony camera found. Turn the camera on, set:" >&2
        echo "  USB Connection -> Mass Storage" >&2
        echo "then plug in USB and run this script again." >&2
        exit 1
    fi
    if grep -q '054c:05be' <<<"$usb"; then
        echo >&2
        echo "Camera is in the 054c:05be timeout state. Turn the camera off/on," >&2
        echo "reconnect USB, and run this script again." >&2
        exit 1
    fi
fi

DEPLOY=(
    "$VENV_DIR/bin/python" "$ROOT/tools/deploy_hud.py"
    --target "$TARGET" --pmca-dir "$PMCA_DIR"
)

echo "==> Reloading looks (sudo is needed to access the camera's USB interface)"
if [[ $EUID -eq 0 ]]; then
    "${DEPLOY[@]}" "$@"
else
    sudo -- "${DEPLOY[@]}" "$@"
fi

echo
echo "==> Looks reloaded. Unplug USB, wait for Live View, then hold ? to open the picker."
