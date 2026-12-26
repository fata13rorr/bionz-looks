#!/usr/bin/env python3
"""Offline `.blook` v2 decoder and visual preview renderer (pure Python).

Decodes the actual compiled 2,144-byte `.blook` v2 binary (not the recipe JSON)
and simulates the CXD4132 CamCore CC hardware pipeline:
  1. sRGB decode -> 3x3 Q10 color matrix (`matrix_main` or `--live-view`)
  2. 96-knot 9-segment log2 piecewise gamma curve
  3. 5x9x9 YCbCr 3D LUT with trilinear interpolation in Sony's companded chroma
     code domain (`u in [-128, +128]`), expanding back to linear YCbCr -> RGB.

NOTE: Preview colors are UNCALIBRATED until stock camera gamma/matrix curves are
measured on hardware (assumes sRGB input and identity stock matrix).
"""

from __future__ import annotations

import argparse
import math
import pathlib
import struct
import sys
import zlib
from typing import List, Sequence, Tuple

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import cube_to_blook as ctb  # noqa: E402


class BlookPipeline:
    """Hardware-model evaluator decoded directly from a `.blook` v2 binary."""

    def __init__(self, look: dict, scatter: Sequence[int], use_lv_matrix: bool = False):
        self.look = look
        self.flags = int(look["flags"])
        self.knots = ctb.gamma_knot_inputs(look["gamma_seg_counts"])
        self.gamma_out = [v / 1023.0 for v in look["gamma"]]
        self.use_gamma = bool(self.flags & ctb.BLOOK_HAS_GAMMA)
        if use_lv_matrix:
            self.use_matrix = bool(self.flags & ctb.BLOOK_HAS_LV_MATRIX)
            self.matrix = look["matrix_lv"]
        else:
            self.use_matrix = bool(self.flags & ctb.BLOOK_HAS_MATRIX)
            self.matrix = look["matrix_main"]
        self.use_lut3d = bool(self.flags & ctb.BLOOK_HAS_LUT3D)

        # Unscatter hardware 405-word 8-bank table back to logical [y*81 + cb*9 + cr]
        self.lut_grid: List[Tuple[int, int, int]] = [(0, 0, 0)] * 405
        if self.use_lut3d:
            raw_lut = look["lut3d"]
            for logical_idx, slot in enumerate(scatter):
                self.lut_grid[logical_idx] = ctb.unpack_lut3d_word(raw_lut[slot])

    @classmethod
    def from_file(
        cls,
        path: pathlib.Path,
        scatter_path: pathlib.Path = ctb.DEFAULT_SCATTER_PATH,
        use_lv_matrix: bool = False,
    ) -> "BlookPipeline":
        look = ctb.deserialize_blook(path.read_bytes())
        scatter = ctb.load_scatter_map(scatter_path)
        return cls(look, scatter, use_lv_matrix=use_lv_matrix)

    def _sample_lut3d(self, y: float, u_cb: float, u_cr: float) -> Tuple[float, float, float]:
        fy = ctb.clamp(y, 0.0, 1.0) * 4.0
        fcb = (ctb.clamp(u_cb, -128.0, 128.0) + 128.0) / 32.0
        fcr = (ctb.clamp(u_cr, -128.0, 128.0) + 128.0) / 32.0

        y0 = min(3, int(math.floor(fy)))
        cb0 = min(7, int(math.floor(fcb)))
        cr0 = min(7, int(math.floor(fcr)))
        ty, tcb, tcr = fy - y0, fcb - cb0, fcr - cr0

        def at(yi: int, cbi: int, cri: int) -> Tuple[int, int, int]:
            return self.lut_grid[yi * 81 + cbi * 9 + cri]

        c000 = at(y0, cb0, cr0)
        c001 = at(y0, cb0, cr0 + 1)
        c010 = at(y0, cb0 + 1, cr0)
        c011 = at(y0, cb0 + 1, cr0 + 1)
        c100 = at(y0 + 1, cb0, cr0)
        c101 = at(y0 + 1, cb0, cr0 + 1)
        c110 = at(y0 + 1, cb0 + 1, cr0)
        c111 = at(y0 + 1, cb0 + 1, cr0 + 1)

        out = []
        for ch in range(3):
            c00 = c000[ch] * (1.0 - tcr) + c001[ch] * tcr
            c01 = c010[ch] * (1.0 - tcr) + c011[ch] * tcr
            c10 = c100[ch] * (1.0 - tcr) + c101[ch] * tcr
            c11 = c110[ch] * (1.0 - tcr) + c111[ch] * tcr
            c0 = c00 * (1.0 - tcb) + c01 * tcb
            c1 = c10 * (1.0 - tcb) + c11 * tcb
            out.append(c0 * (1.0 - ty) + c1 * ty)
        return out[0], out[1], out[2]

    def apply_rgb(self, r: float, g: float, b: float) -> Tuple[float, float, float]:
        """Apply decoded `.blook` pipeline to an sRGB pixel in [0, 1]^3."""
        rl, gl, bl = ctb.srgb_decode(r), ctb.srgb_decode(g), ctb.srgb_decode(b)

        if self.use_matrix:
            m = self.matrix
            rm = ctb.clamp((m[0] * rl + m[1] * gl + m[2] * bl) / 1024.0, 0.0, 1.0)
            gm = ctb.clamp((m[3] * rl + m[4] * gl + m[5] * bl) / 1024.0, 0.0, 1.0)
            bm = ctb.clamp((m[6] * rl + m[7] * gl + m[8] * bl) / 1024.0, 0.0, 1.0)
        else:
            rm, gm, bm = rl, gl, bl

        if self.use_gamma:
            rg = ctb.eval_remapped_gamma(ctb.srgb_encode(rm), self.gamma_out)
            gg = ctb.eval_remapped_gamma(ctb.srgb_encode(gm), self.gamma_out)
            bg = ctb.eval_remapped_gamma(ctb.srgb_encode(bm), self.gamma_out)
        else:
            rg, gg, bg = ctb.srgb_encode(rm), ctb.srgb_encode(gm), ctb.srgb_encode(bm)

        if self.use_lut3d:
            y, cb, cr = ctb.rgb_to_ycbcr(rg, gg, bg)
            u_cb = ctb.chroma_linear_to_code(cb)
            u_cr = ctb.chroma_linear_to_code(cr)
            dy, dcb, dcr = self._sample_lut3d(y, u_cb, u_cr)
            y_out = ctb.clamp(y + dy / ctb.LUT_DY_SCALE, 0.0, 1.0)
            cb_out = ctb.chroma_code_to_linear(ctb.clamp(u_cb + dcb * 0.75, -128.0, 128.0))
            cr_out = ctb.chroma_code_to_linear(ctb.clamp(u_cr + dcr * 0.75, -128.0, 128.0))
            return ctb.ycbcr_to_rgb(y_out, cb_out, cr_out)

        return rg, gg, bg


# Classic 18-patch + 6-grey ColorChecker-style calibration reference (sRGB 0..255)
CHART_PATCHES: List[Tuple[int, int, int]] = [
    (115, 82, 68), (194, 150, 130), (98, 122, 157), (87, 108, 67), (133, 128, 177), (103, 189, 170),
    (214, 126, 44), (80, 91, 166), (193, 90, 99), (94, 60, 108), (157, 188, 64), (224, 163, 46),
    (56, 61, 150), (70, 148, 73), (175, 54, 60), (231, 199, 31), (187, 86, 149), (8, 133, 161),
    (243, 243, 242), (200, 200, 200), (160, 160, 160), (122, 122, 121), (85, 85, 85), (52, 52, 52),
]


def render_split_chart(pipeline: BlookPipeline, cell: int = 40) -> Tuple[int, int, bytearray]:
    """Render a 6x4 swatch chart + grey ramp + hue sweep (top half original, bottom half look)."""
    cols, rows = 6, 4
    width = cols * cell
    chart_h = rows * cell
    ramp_h = cell
    height = chart_h + ramp_h * 2
    rgb = bytearray(width * height * 3)

    def put(x: int, y: int, r: float, g: float, b: float) -> None:
        idx = (y * width + x) * 3
        rgb[idx] = max(0, min(255, int(round(r * 255.0))))
        rgb[idx + 1] = max(0, min(255, int(round(g * 255.0))))
        rgb[idx + 2] = max(0, min(255, int(round(b * 255.0))))

    # 24 color patches: top half stock reference, bottom half look-processed
    for p_idx, (pr, pg, pb) in enumerate(CHART_PATCHES):
        cx = (p_idx % cols) * cell
        cy = (p_idx // cols) * cell
        src = (pr / 255.0, pg / 255.0, pb / 255.0)
        dst = pipeline.apply_rgb(*src)
        for dy in range(cell):
            col = src if dy < cell // 2 else dst
            for dx in range(cell):
                put(cx + dx, cy + dy, *col)

    # Neutral grey ramp (top half stock, bottom half look)
    for x in range(width):
        v = x / max(1, width - 1)
        dst = pipeline.apply_rgb(v, v, v)
        for dy in range(ramp_h):
            col = (v, v, v) if dy < ramp_h // 2 else dst
            put(x, chart_h + dy, *col)

    # Hue / saturation sweep (top half stock, bottom half look)
    for x in range(width):
        ang = 2.0 * math.pi * x / max(1, width)
        r = 0.5 + 0.45 * math.cos(ang)
        g = 0.5 + 0.45 * math.cos(ang - 2.0 * math.pi / 3.0)
        b = 0.5 + 0.45 * math.cos(ang + 2.0 * math.pi / 3.0)
        dst = pipeline.apply_rgb(r, g, b)
        for dy in range(ramp_h):
            col = (r, g, b) if dy < ramp_h // 2 else dst
            put(x, chart_h + ramp_h + dy, *col)

    return width, height, rgb


def encode_png(width: int, height: int, rgb: bytes) -> bytes:
    """Zero-dependency 8-bit RGB PNG encoder."""
    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    raw_rows = bytearray()
    stride = width * 3
    for y in range(height):
        raw_rows.append(0)  # Filter type 0 (None)
        raw_rows.extend(rgb[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    note = b"Comment\x00UNCALIBRATED bionz-looks hardware model preview (sRGB input assumed)"
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"tEXt", note)
        + chunk(b"IDAT", zlib.compress(bytes(raw_rows), level=6))
        + chunk(b"IEND", b"")
    )


def read_ppm(path: pathlib.Path) -> Tuple[int, int, bytes]:
    """Minimal binary P6 PPM reader (no external imaging libraries required)."""
    raw = path.read_bytes()
    idx = 0
    tokens = []
    while len(tokens) < 4:
        while idx < len(raw) and raw[idx] in b" \t\r\n":
            idx += 1
        if idx < len(raw) and raw[idx] == ord("#"):
            while idx < len(raw) and raw[idx] != ord("\n"):
                idx += 1
            continue
        start = idx
        while idx < len(raw) and raw[idx] not in b" \t\r\n":
            idx += 1
        tokens.append(raw[start:idx])
    if tokens[0] != b"P6":
        raise ValueError(f"Only binary P6 PPM is supported without Pillow, got {tokens[0]!r}")
    w, h, maxv = int(tokens[1]), int(tokens[2]), int(tokens[3])
    if maxv != 255:
        raise ValueError(f"Unsupported PPM maxval {maxv} (expected 255)")
    idx += 1  # single whitespace byte after maxval
    pixels = raw[idx : idx + w * h * 3]
    if len(pixels) != w * h * 3:
        raise ValueError("Truncated PPM pixel payload")
    return w, h, pixels


def transform_rgb_buffer(pipeline: BlookPipeline, pixels: bytes) -> bytearray:
    out = bytearray(len(pixels))
    for i in range(0, len(pixels), 3):
        ro, go, bo = pipeline.apply_rgb(pixels[i] / 255.0, pixels[i + 1] / 255.0, pixels[i + 2] / 255.0)
        out[i] = max(0, min(255, int(round(ro * 255.0))))
        out[i + 1] = max(0, min(255, int(round(go * 255.0))))
        out[i + 2] = max(0, min(255, int(round(bo * 255.0))))
    return out


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Decode a compiled .blook v2 binary and render an UNCALIBRATED preview PNG/PPM"
    )
    ap.add_argument("blook", type=pathlib.Path, help="Compiled .blook v2 file")
    ap.add_argument("-i", "--input-ppm", type=pathlib.Path, default=None, help="Optional P6 PPM input image")
    ap.add_argument("-o", "--output", type=pathlib.Path, required=True, help="Output .png or .ppm path")
    ap.add_argument("--live-view", action="store_true", help="Evaluate matrix_lv instead of matrix_main")
    ap.add_argument("--cell", type=int, default=40, help="Swatch cell size in pixels for synthetic chart")
    ap.add_argument("--scatter", type=pathlib.Path, default=ctb.DEFAULT_SCATTER_PATH)
    args = ap.parse_args()

    pipe = BlookPipeline.from_file(args.blook, scatter_path=args.scatter, use_lv_matrix=args.live_view)
    print(
        f"Previewing {args.blook} (name={pipe.look['name']!r}, flags=0x{pipe.flags:x}) "
        "— UNCALIBRATED (assumes sRGB input & identity stock matrix)"
    )

    if args.input_ppm is not None:
        w, h, src_rgb = read_ppm(args.input_ppm)
        out_rgb = transform_rgb_buffer(pipe, src_rgb)
    else:
        w, h, out_rgb = render_split_chart(pipe, cell=args.cell)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    if args.output.suffix.lower() == ".ppm":
        header = f"P6\n# UNCALIBRATED bionz-looks preview\n{w} {h}\n255\n".encode("ascii")
        args.output.write_bytes(header + bytes(out_rgb))
    else:
        args.output.write_bytes(encode_png(w, h, bytes(out_rgb)))
    print(f"Wrote {args.output} ({w}x{h})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
