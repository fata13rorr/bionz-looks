#!/usr/bin/env python3
"""Offline unit tests for tools/preview_blook.py."""

import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import cube_to_blook as ctb
import preview_blook as pb


class TestPreviewBlook(unittest.TestCase):
    def setUp(self) -> None:
        self.scatter = ctb.load_scatter_map()

    def test_identity_cube_blook_roundtrip_is_near_identity(self) -> None:
        n = 5
        table = [(r / (n - 1), g / (n - 1), b / (n - 1)) for b in range(n) for g in range(n) for r in range(n)]
        look = ctb.compile_cube(ctb.CubeLUT(n, table, title="Identity"), self.scatter)
        blob = ctb.serialize_blook(look)
        pipe = pb.BlookPipeline(ctb.deserialize_blook(blob), self.scatter)

        for r, g, b in [(0.0, 0.0, 0.0), (0.5, 0.5, 0.5), (1.0, 1.0, 1.0), (0.8, 0.3, 0.2), (0.2, 0.6, 0.9)]:
            ro, go, bo = pipe.apply_rgb(r, g, b)
            self.assertAlmostEqual(ro, r, delta=0.015)
            self.assertAlmostEqual(go, g, delta=0.015)
            self.assertAlmostEqual(bo, b, delta=0.015)

    def test_main_matrix_swap_rb_swaps_red_and_blue(self) -> None:
        spec = {
            "name": "SwapRB",
            "compose_matrix": False,
            "matrix_main_only_q10": [0, 0, 1024, 0, 1024, 0, 1024, 0, 0],
        }
        look = ctb.make_parametric_recipe(spec, self.scatter)
        pipe = pb.BlookPipeline(ctb.deserialize_blook(ctb.serialize_blook(look)), self.scatter)
        ro, go, bo = pipe.apply_rgb(0.85, 0.30, 0.15)
        self.assertAlmostEqual(ro, 0.15, delta=0.01)
        self.assertAlmostEqual(go, 0.30, delta=0.01)
        self.assertAlmostEqual(bo, 0.85, delta=0.01)

    def test_gamma_invert_flips_midtones_and_white(self) -> None:
        spec = {"name": "Invert", "gamma": {"mode": "invert"}}
        look = ctb.make_parametric_recipe(spec, self.scatter)
        pipe = pb.BlookPipeline(ctb.deserialize_blook(ctb.serialize_blook(look)), self.scatter)
        r0, g0, b0 = pipe.apply_rgb(0.0, 0.0, 0.0)
        r1, g1, b1 = pipe.apply_rgb(1.0, 1.0, 1.0)
        self.assertGreater(r0, 0.98)
        self.assertLess(r1, 0.05)

    def test_png_and_ppm_rendering(self) -> None:
        spec = {"name": "Invert", "gamma": {"mode": "invert"}}
        look = ctb.make_parametric_recipe(spec, self.scatter)
        pipe = pb.BlookPipeline(ctb.deserialize_blook(ctb.serialize_blook(look)), self.scatter)
        w, h, rgb = pb.render_split_chart(pipe, cell=8)
        self.assertEqual((w, h), (48, 48))
        png = pb.encode_png(w, h, bytes(rgb))
        self.assertTrue(png.startswith(b"\x89PNG\r\n\x1a\n"))
        self.assertIn(b"UNCALIBRATED", png)

        with tempfile.TemporaryDirectory() as td:
            ppm_in = pathlib.Path(td) / "in.ppm"
            ppm_in.write_bytes(b"P6\n2 2\n255\n" + bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 128, 128, 128]))
            rw, rh, pix = pb.read_ppm(ppm_in)
            self.assertEqual((rw, rh), (2, 2))
            out = pb.transform_rgb_buffer(pipe, pix)
            self.assertEqual(len(out), 12)


if __name__ == "__main__":
    unittest.main()
