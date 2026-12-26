#!/usr/bin/env python3
"""Offline verification tests for cube_to_blook.py and RX100 II `.blook` binary format."""

import pathlib
import struct
import sys
import tempfile
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import cube_to_blook as ctb


class TestCubeToBlook(unittest.TestCase):
    def setUp(self) -> None:
        self.scatter = ctb.load_scatter_map()

    def test_scatter_map_bijection(self) -> None:
        self.assertEqual(len(self.scatter), 405)
        self.assertEqual(sorted(self.scatter), list(range(405)))

    def test_lut3d_word_roundtrip(self) -> None:
        for dy, dcr, dcb in [(0, 0, 0), (-64, 63, -1), (63, -64, 32), (-17, 29, -41)]:
            w = ctb.pack_lut3d_word(dy, dcr, dcb)
            self.assertEqual(w & ~0x007F7F7F, 0)
            self.assertEqual(ctb.unpack_lut3d_word(w), (dy, dcr, dcb))

    def test_identity_cube_produces_identity_matrix_and_zero_lut(self) -> None:
        n = 5
        lines = ["TITLE \"Identity\"", f"LUT_3D_SIZE {n}"]
        for b in range(n):
            for g in range(n):
                for r in range(n):
                    lines.append(f"{r/(n-1):.6f} {g/(n-1):.6f} {b/(n-1):.6f}")
        with tempfile.TemporaryDirectory() as td:
            p = pathlib.Path(td) / "id.cube"
            p.write_text("\n".join(lines), encoding="utf-8")
            cube = ctb.CubeLUT.from_file(p)
            look = ctb.compile_cube(cube, self.scatter)
            blob = ctb.serialize_blook(look)

        self.assertEqual(len(blob), 2108)
        magic, ver, flags = struct.unpack_from("<4sII", blob, 0)
        self.assertEqual(magic, b"BLOK")
        self.assertEqual(ver, 1)
        self.assertEqual(flags, 0x0F)
        # Verify CRC32 matches C loader expectation
        expected_crc = zlib.crc32(blob[:-4]) & 0xFFFFFFFF
        actual_crc = struct.unpack_from("<I", blob, len(blob) - 4)[0]
        self.assertEqual(actual_crc, expected_crc)
        # Identity matrix close to diag(1024, 1024, 1024)
        mat = look["matrix_main"]
        for i in range(3):
            for j in range(3):
                target = 1024 if i == j else 0
                self.assertAlmostEqual(mat[i * 3 + j], target, delta=2)
        # Zero residual 3D LUT
        for w in look["lut3d"]:
            dy, dcr, dcb = ctb.unpack_lut3d_word(w)
            self.assertLessEqual(abs(dy), 1)
            self.assertLessEqual(abs(dcr), 1)
            self.assertLessEqual(abs(dcb), 1)

    def test_recipes_json_builds_valid_blooks(self) -> None:
        import json
        specs = json.loads((ROOT / "presets" / "recipes.json").read_text(encoding="utf-8"))
        self.assertGreaterEqual(len(specs), 5)
        for spec in specs:
            look = ctb.make_parametric_recipe(spec, self.scatter)
            blob = ctb.serialize_blook(look)
            self.assertEqual(len(blob), 2108)
            self.assertEqual(struct.unpack_from("<I", blob, 2104)[0], zlib.crc32(blob[:-4]) & 0xFFFFFFFF)


if __name__ == "__main__":
    unittest.main()
