#!/usr/bin/env python3
"""Offline verification tests for cube_to_blook.py and RX100 II `.blook` v2 format."""

import itertools
import json
import math
import pathlib
import struct
import sys
import tempfile
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import cube_to_blook as ctb


class TestCubeToBlookV2(unittest.TestCase):
    def setUp(self) -> None:
        self.scatter = ctb.load_scatter_map()

    def test_scatter_map_bijection(self) -> None:
        self.assertEqual(len(self.scatter), 405)
        self.assertEqual(sorted(self.scatter), list(range(405)))

    def test_gamma_knots_match_hardware_segments(self) -> None:
        knots = ctb.gamma_knot_inputs(ctb.STOCK_GAMMA_SEG_COUNTS)
        self.assertEqual(len(knots), 96)
        self.assertAlmostEqual(knots[0] * 2048, 0.0)
        self.assertAlmostEqual(knots[8] * 2048, 16.0)
        self.assertAlmostEqual(knots[24] * 2048, 32.0)
        self.assertAlmostEqual(knots[48] * 2048, 128.0)
        self.assertAlmostEqual(knots[64] * 2048, 256.0)
        self.assertAlmostEqual(knots[72] * 2048, 512.0)
        self.assertAlmostEqual(knots[88] * 2048, 1024.0)
        self.assertAlmostEqual(knots[95] * 2048, 1920.0)

    def test_lut3d_asymmetric_bit_positions(self) -> None:
        # H5: verify exact hardware packing: dY [22:16], dCb [14:8], dCr [6:0]
        w, clipped = ctb.pack_lut3d_word(11, -23, 37)
        self.assertFalse(clipped)
        self.assertEqual((w >> 16) & 0x7F, 11)
        self.assertEqual((w >> 8) & 0x7F, (-23) & 0x7F)
        self.assertEqual(w & 0x7F, 37)
        self.assertEqual(ctb.unpack_lut3d_word(w), (11, -23, 37))

        # Clipping detection
        _, clipped2 = ctb.pack_lut3d_word(80, 0, 0)
        self.assertTrue(clipped2)

    def test_neutral_power_cube_does_not_double_apply_tone(self) -> None:
        # H11: A neutral x^1.5 cube must keep matrix rows summing to 1024 and near-zero mid-grey dY
        n = 5
        lines = ['TITLE "NeutralGamma15"', f"LUT_3D_SIZE {n}"]
        for b in range(n):
            for g in range(n):
                for r in range(n):
                    lines.append(
                        f"{(r/(n-1))**1.5:.6f} {(g/(n-1))**1.5:.6f} {(b/(n-1))**1.5:.6f}"
                    )
        with tempfile.TemporaryDirectory() as td:
            p = pathlib.Path(td) / "gam15.cube"
            p.write_text("\n".join(lines), encoding="utf-8")
            cube = ctb.CubeLUT.from_file(p)
            look = ctb.compile_cube(cube, self.scatter)
            blob = ctb.serialize_blook(look)

        self.assertEqual(len(blob), 2144)
        magic, ver, flags = struct.unpack_from("<4sII", blob, 0)
        self.assertEqual(magic, b"BLOK")
        self.assertEqual(ver, 2)
        self.assertEqual(flags, 0x1F)
        self.assertEqual(struct.unpack_from("<I", blob, 2140)[0], zlib.crc32(blob[:-4]) & 0xFFFFFFFF)

        mat = look["matrix_main"]
        for row in range(3):
            self.assertEqual(sum(mat[row * 3 : row * 3 + 3]), 1024)
            self.assertAlmostEqual(mat[row * 3 + row], 1024, delta=15)

        # Mid-grey lattice node (y=2, cb=4, cr=4) must have near-zero dY residual
        mid_slot = self.scatter[2 * 81 + 4 * 9 + 4]
        dy, dcb, dcr = ctb.unpack_lut3d_word(look["lut3d"][mid_slot])
        self.assertLessEqual(abs(dy), 3)
        self.assertLessEqual(abs(dcb), 2)
        self.assertLessEqual(abs(dcr), 2)

    def test_recipes_json_valid_unique_slots_and_blook_v2(self) -> None:
        specs = json.loads((ROOT / "presets" / "recipes.json").read_text(encoding="utf-8"))
        seen_slots = set()
        for spec in specs:
            slot = spec.get("creative_style_slot")
            if slot is not None:
                self.assertIn(slot, ctb.VALID_CUSTOM_STYLE_SLOTS)
                self.assertNotIn(slot, seen_slots)
                seen_slots.add(slot)
            look = ctb.make_parametric_recipe(spec, self.scatter)
            blob = ctb.serialize_blook(look)
            self.assertEqual(len(blob), 2144)
            self.assertEqual(struct.unpack_from("<I", blob, 2140)[0], zlib.crc32(blob[:-4]) & 0xFFFFFFFF)
        # Ensure all 5 valid custom slots are populated
        self.assertEqual(seen_slots, ctb.VALID_CUSTOM_STYLE_SLOTS)

    def test_identity_cube_produces_zero_lut_residuals(self) -> None:
        n = 5
        table = [(r / (n - 1), g / (n - 1), b / (n - 1)) for b in range(n) for g in range(n) for r in range(n)]
        cube = ctb.CubeLUT(n, table, title="Identity")
        look = ctb.compile_cube(cube, self.scatter)
        self.assertEqual(look["matrix_main"], [1024, 0, 0, 0, 1024, 0, 0, 0, 1024])
        nonzero = [w for w in look["lut3d"] if w != 0]
        self.assertEqual(len(nonzero), 0)

    def test_chroma_companding_knots_and_roundtrip(self) -> None:
        expected = [(0, 0.0), (32, 55 / 1024), (64, 143 / 1024), (96, 285 / 1024), (128, 0.5)]
        for code, lin in expected:
            self.assertAlmostEqual(ctb.chroma_code_to_linear(code), lin, places=6)
            self.assertAlmostEqual(ctb.chroma_code_to_linear(-code), -lin, places=6)
            self.assertAlmostEqual(ctb.chroma_linear_to_code(lin), code, places=4)
            self.assertAlmostEqual(ctb.chroma_linear_to_code(-lin), -code, places=4)

    def test_deserialize_blook_roundtrip_and_crc(self) -> None:
        specs = json.loads((ROOT / "presets" / "recipes.json").read_text(encoding="utf-8"))
        look = ctb.make_parametric_recipe(specs[4], self.scatter)
        blob = ctb.serialize_blook(look)
        decoded = ctb.deserialize_blook(blob)
        self.assertEqual(decoded, look)

        bad = bytearray(blob)
        bad[50] ^= 0xFF
        with self.assertRaises(ValueError):
            ctb.deserialize_blook(bytes(bad))

    def test_unknown_cube_keyword_reports_line_number(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            p = pathlib.Path(td) / "bad.cube"
            p.write_text("LUT_3D_SIZE 2\nBOGUS_DIRECTIVE 123\n", encoding="utf-8")
            with self.assertRaises(ValueError) as ctx:
                ctb.CubeLUT.from_file(p)
            self.assertIn(":2:", str(ctx.exception))

    def test_color_recipes_distinct_gamma_matrix_and_monotonic(self) -> None:
        """Every color film preset must be monotonic and perceptually distinct (mean dE76 >= 5.0)."""
        specs = json.loads((ROOT / "presets" / "recipes.json").read_text(encoding="utf-8"))
        color_specs = [
            s for s in specs
            if not s["name"].startswith("Test")
            and "B&W" not in s["name"]
            and "BW" not in s["name"]
        ]
        self.assertGreaterEqual(len(color_specs), 18)

        # 26-patch ColorChecker + daylight scene chart (sRGB 0..255)
        patches = [
            (115, 82, 68), (204, 150, 130), (98, 122, 157), (87, 108, 67),
            (133, 128, 177), (103, 189, 170), (214, 126, 44), (80, 91, 166),
            (193, 90, 99), (94, 60, 108), (157, 188, 64), (224, 163, 46),
            (56, 61, 150), (70, 148, 73), (175, 54, 60), (231, 199, 31),
            (187, 86, 149), (8, 133, 161), (236, 236, 234), (200, 200, 200),
            (160, 160, 160), (122, 122, 121), (85, 85, 85), (40, 40, 40),
            (140, 180, 215), (175, 165, 150),
        ]
        knots_11 = [k * 2048.0 for k in ctb.gamma_knot_inputs(ctb.STOCK_GAMMA_SEG_COUNTS)]
        stock_g = ctb.STOCK_GAMMA_CURVE_96

        # Unique monotone prefix of stock gamma for inversion
        uniq_y, uniq_x = [], []
        for x, y in zip(knots_11, stock_g):
            if not uniq_y or y > uniq_y[-1]:
                uniq_y.append(float(y))
                uniq_x.append(x)

        def interp1(val: float, xs, ys) -> float:
            if val <= xs[0]:
                return ys[0]
            if val >= xs[-1]:
                return ys[-1]
            for i in range(len(xs) - 1):
                if xs[i] <= val <= xs[i + 1]:
                    dx = xs[i + 1] - xs[i]
                    t = 0.0 if dx == 0.0 else (val - xs[i]) / dx
                    return ys[i] + t * (ys[i + 1] - ys[i])
            return ys[-1]

        def srgb_to_lab(rgb):
            lin = [c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in rgb]
            x = (0.4124 * lin[0] + 0.3576 * lin[1] + 0.1805 * lin[2]) / 0.9505
            y = (0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2]) / 1.0000
            z = (0.0193 * lin[0] + 0.1192 * lin[1] + 0.9505 * lin[2]) / 1.0890
            f = [v ** (1.0 / 3.0) if v > 0.008856 else 7.787 * v + 16.0 / 116.0 for v in (x, y, z)]
            return (116.0 * f[1] - 16.0, 500.0 * (f[0] - f[1]), 200.0 * (f[1] - f[2]))

        lin_patches = [
            tuple(interp1(c / 255.0 * 1023.0, uniq_y, uniq_x) for c in p)
            for p in patches
        ]

        rendered_lab = {}
        for spec in color_specs:
            look = ctb.make_parametric_recipe(spec, self.scatter)
            g = look["gamma"]
            for i in range(len(g) - 1):
                self.assertLessEqual(g[i], g[i + 1], f"Non-monotonic gamma in {spec['name']} at knot {i}")
            m = [v / 1024.0 for v in spec["matrix_q10"]]
            labs = []
            for r, gr, b in lin_patches:
                ro = ctb.clamp(m[0] * r + m[1] * gr + m[2] * b, 0.0, 2047.0)
                go = ctb.clamp(m[3] * r + m[4] * gr + m[5] * b, 0.0, 2047.0)
                bo = ctb.clamp(m[6] * r + m[7] * gr + m[8] * b, 0.0, 2047.0)
                srgb = (
                    interp1(ro, knots_11, g) / 1023.0,
                    interp1(go, knots_11, g) / 1023.0,
                    interp1(bo, knots_11, g) / 1023.0,
                )
                labs.append(srgb_to_lab(srgb))
            rendered_lab[spec["name"]] = labs

        min_de = 999.0
        min_pair = None
        for a, b in itertools.combinations(rendered_lab, 2):
            de = sum(
                math.sqrt((la[0] - lb[0]) ** 2 + (la[1] - lb[1]) ** 2 + (la[2] - lb[2]) ** 2)
                for la, lb in zip(rendered_lab[a], rendered_lab[b])
            ) / len(patches)
            if de < min_de:
                min_de = de
                min_pair = (a, b)
            self.assertGreaterEqual(
                de, 5.0, f"Color looks too similar: {a!r} vs {b!r} mean dE76 = {de:.2f} < 5.0"
            )
        self.assertIsNotNone(min_pair)


if __name__ == "__main__":
    unittest.main()
