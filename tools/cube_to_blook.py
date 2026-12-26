#!/usr/bin/env python3
"""Compile a .cube 3D LUT (or built-in recipe JSON) into a RX100 II `.blook` file.

Pure Python (no numpy dependency required) so it runs anywhere with Python 3.8+.
Outputs a verified 2,108-byte `BLOK` v1 binary ready for CXD4132 CamCore CC SRAM:
  - 96 x u32 hardware 1D gamma curve (0xF4015300)
  - 3x3 Q10 main/still color matrix (0xF401550C)
  - 3x3 Q10 signed 13-bit live-view color matrix (0xF401C308)
  - 405 x u32 pre-scattered 8-bank hardware 3D LUT (0xF4017000..0xF4017800)
"""

from __future__ import annotations

import argparse
import json
import math
import pathlib
import struct
import zlib
from typing import List, Sequence, Tuple

BLOOK_MAGIC = b"BLOK"
BLOOK_VERSION = 1

BLOOK_HAS_GAMMA = 1 << 0
BLOOK_HAS_MATRIX = 1 << 1
BLOOK_HAS_LUT3D = 1 << 2
BLOOK_HAS_LV_MATRIX = 1 << 3

DEFAULT_SCATTER_PATH = pathlib.Path(__file__).resolve().parent / "data" / "rx100m2_scatter.json"

# Rec.709 / sRGB <-> YCbCr (full-range 0..1 / -0.5..0.5)
KR, KG, KB = 0.2126, 0.7152, 0.0722


def clamp(v: float, lo: float, hi: float) -> float:
    return lo if v < lo else (hi if v > hi else v)


def rgb_to_ycbcr(r: float, g: float, b: float) -> Tuple[float, float, float]:
    y = KR * r + KG * g + KB * b
    cb = (b - y) / (2.0 * (1.0 - KB))
    cr = (r - y) / (2.0 * (1.0 - KR))
    return y, cb, cr


def ycbcr_to_rgb(y: float, cb: float, cr: float) -> Tuple[float, float, float]:
    r = y + 2.0 * (1.0 - KR) * cr
    b = y + 2.0 * (1.0 - KB) * cb
    g = (y - KR * r - KB * b) / KG
    return clamp(r, 0.0, 1.0), clamp(g, 0.0, 1.0), clamp(b, 0.0, 1.0)


def srgb_encode(x: float) -> float:
    x = clamp(x, 0.0, 1.0)
    if x <= 0.0031308:
        return 12.92 * x
    return 1.055 * (x ** (1.0 / 2.4)) - 0.055


def srgb_decode(x: float) -> float:
    x = clamp(x, 0.0, 1.0)
    if x <= 0.04045:
        return x / 12.92
    return ((x + 0.055) / 1.055) ** 2.4


class CubeLUT:
    """Standard Adobe/Resolve 3D .cube LUT with trilinear interpolation."""

    def __init__(self, size: int, table: List[Tuple[float, float, float]],
                 domain_min=(0.0, 0.0, 0.0), domain_max=(1.0, 1.0, 1.0), title=""):
        self.size = size
        self.table = table  # R fastest, then G, then B (Adobe .cube spec)
        self.domain_min = domain_min
        self.domain_max = domain_max
        self.title = title

    @classmethod
    def from_file(cls, path: pathlib.Path) -> "CubeLUT":
        size = 0
        dmin = [0.0, 0.0, 0.0]
        dmax = [1.0, 1.0, 1.0]
        title = path.stem
        entries: List[Tuple[float, float, float]] = []

        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            for raw in f:
                line = raw.strip()
                if not line or line.startswith("#"):
                    continue
                upper = line.upper()
                if upper.startswith("TITLE"):
                    parts = line.split(None, 1)
                    if len(parts) == 2:
                        title = parts[1].strip().strip('"')
                    continue
                if upper.startswith("LUT_3D_SIZE"):
                    size = int(line.split()[1])
                    continue
                if upper.startswith("DOMAIN_MIN"):
                    dmin = [float(x) for x in line.split()[1:4]]
                    continue
                if upper.startswith("DOMAIN_MAX"):
                    dmax = [float(x) for x in line.split()[1:4]]
                    continue
                if upper.startswith(("LUT_1D_SIZE", "LUT_1D_INPUT_RANGE", "LUT_3D_INPUT_RANGE")):
                    raise ValueError(f"Unsupported 1D/custom range directive in .cube: {line}")
                parts = line.split()
                if len(parts) >= 3:
                    entries.append((float(parts[0]), float(parts[1]), float(parts[2])))

        if size < 2:
            raise ValueError(f"Invalid or missing LUT_3D_SIZE in {path}")
        expected = size * size * size
        if len(entries) != expected:
            raise ValueError(f"Expected {expected} LUT entries for size {size}, got {len(entries)}")
        return cls(size, entries, tuple(dmin), tuple(dmax), title)

    def _at(self, ri: int, gi: int, bi: int) -> Tuple[float, float, float]:
        n = self.size
        return self.table[(bi * n + gi) * n + ri]

    def sample(self, r: float, g: float, b: float) -> Tuple[float, float, float]:
        n = self.size - 1
        rn = clamp((r - self.domain_min[0]) / max(1e-6, self.domain_max[0] - self.domain_min[0]), 0.0, 1.0) * n
        gn = clamp((g - self.domain_min[1]) / max(1e-6, self.domain_max[1] - self.domain_min[1]), 0.0, 1.0) * n
        bn = clamp((b - self.domain_min[2]) / max(1e-6, self.domain_max[2] - self.domain_min[2]), 0.0, 1.0) * n

        r0 = min(int(math.floor(rn)), n - 1)
        g0 = min(int(math.floor(gn)), n - 1)
        b0 = min(int(math.floor(bn)), n - 1)
        fr, fg, fb = rn - r0, gn - g0, bn - b0

        c000 = self._at(r0, g0, b0)
        c100 = self._at(r0 + 1, g0, b0)
        c010 = self._at(r0, g0 + 1, b0)
        c110 = self._at(r0 + 1, g0 + 1, b0)
        c001 = self._at(r0, g0, b0 + 1)
        c101 = self._at(r0 + 1, g0, b0 + 1)
        c011 = self._at(r0, g0 + 1, b0 + 1)
        c111 = self._at(r0 + 1, g0 + 1, b0 + 1)

        out = []
        for ch in range(3):
            c00 = c000[ch] * (1.0 - fr) + c100[ch] * fr
            c10 = c010[ch] * (1.0 - fr) + c110[ch] * fr
            c01 = c001[ch] * (1.0 - fr) + c101[ch] * fr
            c11 = c011[ch] * (1.0 - fr) + c111[ch] * fr
            c0 = c00 * (1.0 - fg) + c10 * fg
            c1 = c01 * (1.0 - fg) + c11 * fg
            out.append(clamp(c0 * (1.0 - fb) + c1 * fb, 0.0, 1.0))
        return out[0], out[1], out[2]


def load_scatter_map(path: pathlib.Path = DEFAULT_SCATTER_PATH) -> List[int]:
    with open(path, "r", encoding="utf-8") as f:
        obj = json.load(f)
    scatter = obj["scatter_y_cb_cr"]
    if len(scatter) != 405 or sorted(scatter) != list(range(405)):
        raise ValueError("Invalid 405-entry scatter map")
    return scatter


def pack_lut3d_word(dy: int, dcr: int, dcb: int) -> int:
    """Pack 3x 7-bit signed deltas [-64, +63] into a CXD4132 3D LUT SRAM word."""
    dy_c = max(-64, min(63, int(round(dy))))
    dcr_c = max(-64, min(63, int(round(dcr))))
    dcb_c = max(-64, min(63, int(round(dcb))))
    return ((dy_c & 0x7F) << 16) | ((dcr_c & 0x7F) << 8) | (dcb_c & 0x7F)


def unpack_lut3d_word(word: int) -> Tuple[int, int, int]:
    """Decode a CXD4132 3D LUT SRAM word back into signed (dY, dCr, dCb)."""
    def s7(v: int) -> int:
        v &= 0x7F
        return v - 128 if v >= 64 else v
    return s7(word >> 16), s7(word >> 8), s7(word)


def solve_3x3_least_squares(xs: Sequence[Tuple[float, float, float]],
                            ys: Sequence[Tuple[float, float, float]]) -> List[int]:
    """Fit a 3x3 linear matrix M (in Q10, 1024 = 1.0) minimizing ||M x - y||^2."""
    # Normal equations: (X^T X) M^T = X^T Y
    a = [[0.0] * 3 for _ in range(3)]
    b = [[0.0] * 3 for _ in range(3)]
    for x, y in zip(xs, ys):
        for i in range(3):
            for j in range(3):
                a[i][j] += x[i] * x[j]
                b[i][j] += x[i] * y[j]
    # Small ridge regularization for numerical stability
    for i in range(3):
        a[i][i] += 1e-4

    # Gauss-Jordan elimination on 3x3 augmented with 3 RHS columns
    aug = [a[i] + b[i] for i in range(3)]
    for col in range(3):
        piv = max(range(col, 3), key=lambda r: abs(aug[r][col]))
        aug[col], aug[piv] = aug[piv], aug[col]
        div = aug[col][col]
        for j in range(col, 6):
            aug[col][j] /= div
        for r in range(3):
            if r != col:
                f = aug[r][col]
                for j in range(col, 6):
                    aug[r][j] -= f * aug[col][j]

    # Row-major 3x3 matrix in Q10 (clamp to signed 12-bit/13-bit safe range)
    mat_q10: List[int] = []
    for out_ch in range(3):
        for in_ch in range(3):
            val = int(round(aug[in_ch][3 + out_ch] * 1024.0))
            mat_q10.append(max(-2048, min(2047, val)))
    return mat_q10


def compile_cube(cube: CubeLUT, scatter: Sequence[int], name: str | None = None,
                 lut_scale: float = 128.0) -> dict:
    """Decompose a .cube LUT into (gamma[96], matrix_q10[9], lut3d_scattered[405]).

    Pipeline order in CamCore CC:
      1. Linear RGB -> 3x3 Color Matrix (0xF401550C)
      2. 1D Tone Curve / Gamma SRAM (0xF4015300, 96 knots in 0..1023)
      3. YCbCr 5x9x9 Hardware 3D LUT residual deltas (0xF4017000..0xF4017800)
    """
    # 1. Fit neutral 1D tone curve along the gray diagonal
    gamma_96: List[int] = []
    neutral_out = []
    for i in range(96):
        x = i / 95.0
        # Camera gamma SRAM maps linear-ish sensor code -> display tone; apply sRGB base + LUT diagonal
        in_v = srgb_encode(x)
        ro, go, bo = cube.sample(in_v, in_v, in_v)
        lum = KR * ro + KG * go + KB * bo
        neutral_out.append(lum)
        gamma_96.append(int(round(clamp(lum, 0.0, 1.0) * 1023.0)))

    # 2. Fit global 3x3 color matrix in linearized RGB over a 5x5x5 probe grid
    xs, ys = [], []
    for ri in range(5):
        for gi in range(5):
            for bi in range(5):
                r, g, b = ri / 4.0, gi / 4.0, bi / 4.0
                ro, go, bo = cube.sample(r, g, b)
                xs.append((srgb_decode(r), srgb_decode(g), srgb_decode(b)))
                ys.append((srgb_decode(ro), srgb_decode(go), srgb_decode(bo)))
    mat_q10 = solve_3x3_least_squares(xs, ys)

    # 3. Compute residual 5(Y) x 9(Cb) x 9(Cr) 3D LUT deltas and scatter into 8 SRAM banks
    lut3d = [0] * 405
    for yi in range(5):
        y_in = yi / 4.0
        for cbi in range(9):
            cb_in = (cbi - 4) / 8.0  # -0.5 .. +0.5
            for cri in range(9):
                cr_in = (cri - 4) / 8.0
                r_in, g_in, b_in = ycbcr_to_rgb(y_in, cb_in, cr_in)

                # Target from .cube
                rt, gt, bt = cube.sample(r_in, g_in, b_in)
                yt, cbt, crt = rgb_to_ycbcr(rt, gt, bt)

                # Base prediction from fitted 3x3 matrix + neutral curve
                rl, gl, bl = srgb_decode(r_in), srgb_decode(g_in), srgb_decode(b_in)
                rm = clamp((mat_q10[0] * rl + mat_q10[1] * gl + mat_q10[2] * bl) / 1024.0, 0.0, 1.0)
                gm = clamp((mat_q10[3] * rl + mat_q10[4] * gl + mat_q10[5] * bl) / 1024.0, 0.0, 1.0)
                bm = clamp((mat_q10[6] * rl + mat_q10[7] * gl + mat_q10[8] * bl) / 1024.0, 0.0, 1.0)
                yb, cbb, crb = rgb_to_ycbcr(srgb_encode(rm), srgb_encode(gm), srgb_encode(bm))

                dy = (yt - yb) * lut_scale
                dcr = (crt - crb) * lut_scale
                dcb = (cbt - cbb) * lut_scale

                slot = scatter[yi * 81 + cbi * 9 + cri]
                lut3d[slot] = pack_lut3d_word(dy, dcr, dcb)

    return {
        "name": (name or cube.title or "Custom Look")[:31],
        "flags": BLOOK_HAS_GAMMA | BLOOK_HAS_MATRIX | BLOOK_HAS_LUT3D | BLOOK_HAS_LV_MATRIX,
        "gamma": gamma_96,
        "matrix_main": mat_q10,
        "matrix_lv": mat_q10,
        "lut3d": lut3d,
    }


def make_parametric_recipe(spec: dict, scatter: Sequence[int]) -> dict:
    """Build a `.blook` directly from parametric tone curve + 3x3 matrix + optional hue/sat shifts."""
    name = spec["name"][:31]
    flags = 0

    # Gamma curve (96 knots, 0..1023)
    gamma_96 = [int(round(srgb_encode(i / 95.0) * 1023.0)) for i in range(96)]
    if "gamma" in spec:
        g = spec["gamma"]
        mode = g.get("mode", "scurve")
        if mode == "invert":
            gamma_96 = [1023 - int(round(srgb_encode(i / 95.0) * 1023.0)) for i in range(96)]
        else:
            contrast = float(g.get("contrast", 1.0))
            lift = float(g.get("lift", 0.0))
            rolloff = float(g.get("highlight_rolloff", 0.0))
            gamma_pow = float(g.get("power", 1.0))
            gamma_96 = []
            for i in range(96):
                x = srgb_encode(i / 95.0)
                x = clamp(x, 0.0, 1.0) ** gamma_pow
                # Smooth S-curve around 0.5
                if abs(contrast - 1.0) > 1e-4:
                    if x < 0.5:
                        x = 0.5 * ((2.0 * x) ** contrast)
                    else:
                        x = 1.0 - 0.5 * ((2.0 * (1.0 - x)) ** contrast)
                # Shadow lift + highlight shoulder roll-off
                x = lift + x * (1.0 - lift - rolloff * (x ** 2))
                gamma_96.append(int(round(clamp(x, 0.0, 1.0) * 1023.0)))
        flags |= BLOOK_HAS_GAMMA

    # 3x3 Color Matrix (Q10)
    mat_q10 = [1024, 0, 0, 0, 1024, 0, 0, 0, 1024]
    if "matrix_q10" in spec:
        mat_q10 = [int(v) for v in spec["matrix_q10"]]
        if len(mat_q10) != 9:
            raise ValueError("matrix_q10 must have 9 ints")
        flags |= BLOOK_HAS_MATRIX | BLOOK_HAS_LV_MATRIX

    # Optional 3D LUT chroma tint / saturation shaping
    lut3d = [0] * 405
    if "lut3d_tune" in spec:
        t = spec["lut3d_tune"]
        cr_gain = float(t.get("cr_gain", 1.0))
        cb_gain = float(t.get("cb_gain", 1.0))
        shadow_cb = float(t.get("shadow_cb", 0.0))
        shadow_cr = float(t.get("shadow_cr", 0.0))
        hi_cb = float(t.get("highlight_cb", 0.0))
        hi_cr = float(t.get("highlight_cr", 0.0))
        for yi in range(5):
            yf = yi / 4.0
            for cbi in range(9):
                cb_in = (cbi - 4) * 8.0
                for cri in range(9):
                    cr_in = (cri - 4) * 8.0
                    dcb = cb_in * (cb_gain - 1.0) + (1.0 - yf) * shadow_cb + yf * hi_cb
                    dcr = cr_in * (cr_gain - 1.0) + (1.0 - yf) * shadow_cr + yf * hi_cr
                    slot = scatter[yi * 81 + cbi * 9 + cri]
                    lut3d[slot] = pack_lut3d_word(0, int(round(dcr)), int(round(dcb)))
        flags |= BLOOK_HAS_LUT3D

    return {
        "name": name,
        "flags": flags,
        "gamma": gamma_96,
        "matrix_main": mat_q10,
        "matrix_lv": mat_q10,
        "lut3d": lut3d,
    }


def serialize_blook(look: dict) -> bytes:
    """Serialize look dict to 2,108-byte binary `BLOK` v1 format with trailing CRC32."""
    name_bytes = look["name"].encode("ascii", errors="replace")[:31]
    name_padded = name_bytes + b"\x00" * (32 - len(name_bytes))

    body = bytearray()
    body += struct.pack("<4sII32s", BLOOK_MAGIC, BLOOK_VERSION, look["flags"], name_padded)
    body += struct.pack("<96I", *[int(x) & 0x3FF for x in look["gamma"]])
    body += struct.pack("<9i", *[int(x) for x in look["matrix_main"]])
    body += struct.pack("<9hH", *[int(x) for x in look["matrix_lv"]], 0)
    body += struct.pack("<405I", *[int(x) & 0x007F7F7F for x in look["lut3d"]])
    crc = zlib.crc32(body) & 0xFFFFFFFF
    body += struct.pack("<I", crc)
    assert len(body) == 2108, f"Unexpected blook size: {len(body)}"
    return bytes(body)


def main() -> None:
    ap = argparse.ArgumentParser(description="Compile .cube LUT or recipes.json into RX100 II .blook files")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_cube = sub.add_parser("cube", help="Compile a single .cube file to .blook")
    p_cube.add_argument("input", type=pathlib.Path, help="Input .cube 3D LUT")
    p_cube.add_argument("-o", "--output", type=pathlib.Path, required=True, help="Output .blook file")
    p_cube.add_argument("--name", type=str, default=None, help="Override on-camera display name (<=31 ASCII chars)")
    p_cube.add_argument("--scatter", type=pathlib.Path, default=DEFAULT_SCATTER_PATH)

    p_rec = sub.add_parser("recipes", help="Compile all presets from a recipes.json file into an output folder")
    p_rec.add_argument("input", type=pathlib.Path, help="Input recipes.json")
    p_rec.add_argument("-o", "--outdir", type=pathlib.Path, required=True, help="Output directory for .blook files")
    p_rec.add_argument("--scatter", type=pathlib.Path, default=DEFAULT_SCATTER_PATH)

    args = ap.parse_args()
    scatter = load_scatter_map(args.scatter)

    if args.cmd == "cube":
        cube = CubeLUT.from_file(args.input)
        look = compile_cube(cube, scatter, name=args.name)
        blob = serialize_blook(look)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(blob)
        print(f"Wrote {args.output} ({len(blob)} bytes, name={look['name']!r}, flags=0x{look['flags']:x})")
    elif args.cmd == "recipes":
        specs = json.loads(args.input.read_text(encoding="utf-8"))
        args.outdir.mkdir(parents=True, exist_ok=True)
        for spec in specs:
            look = make_parametric_recipe(spec, scatter)
            blob = serialize_blook(look)
            out_path = args.outdir / spec["filename"]
            out_path.write_bytes(blob)
            print(f"Wrote {out_path} ({len(blob)} bytes, slot={spec.get('creative_style_slot')}, name={look['name']!r})")


if __name__ == "__main__":
    main()
