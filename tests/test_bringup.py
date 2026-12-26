#!/usr/bin/env python3
"""Offline unit tests for tools/bringup.py using a mocked SonySenserClient."""

import pathlib
import struct
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import bringup


class MockSenserClient:
    def __init__(self, mem_size: int = bringup.AVCAM_DUMP_SIZE):
        self.base = bringup.AVCAM_DEFAULT_PA
        self.mem = bytearray(mem_size)
        self.mem[4:8] = bringup.ORIL_MAGIC
        for _name, (off, sig) in bringup.WRITER_SIGNATURES.items():
            if off + len(sig) <= mem_size:
                self.mem[off : off + len(sig)] = sig
        self.files = {}
        self.hasp = b"\x03\x00\x00\x00"
        self.shell_output = "Linux 2.6.29.6-rt24-alp_nl armv6l\n/dev/nflasha7 on /tmp type vfat\n"
        self.fail_on_read_at = None
        self.refuse_shell = False

    def readMemory(self, address: int, length: int) -> bytes:
        if self.fail_on_read_at is not None and address >= self.fail_on_read_at:
            raise bringup.BringupError("USB disconnected")
        rel = address - self.base
        if rel < 0 or rel + length > len(self.mem):
            return b""
        return bytes(self.mem[rel : rel + length])

    def readHasp(self) -> bytes:
        return self.hasp

    def writeFile(self, path: str, data: bytes) -> None:
        self.files[path] = data

    def readFile(self, path: str) -> bytes:
        return self.files[path]

    def runShellCommand(self, command: str) -> str:
        if self.refuse_shell:
            raise bringup.BringupError("Terminal refused (HASP level < 3)")
        return self.shell_output


class TestBringup(unittest.TestCase):
    def test_probe_ddr_stock_and_patched(self) -> None:
        client = MockSenserClient()
        res = bringup.probe_ddr(client)
        self.assertTrue(res["oril"])
        self.assertEqual(set(res["writers"].values()), {"stock"})

        # Simulate gamma writer patched to atomic Thumb `bx lr`
        g_off, _ = bringup.WRITER_SIGNATURES["gamma_writer"]
        client.mem[g_off : g_off + 2] = bringup.THUMB_BX_LR
        res2 = bringup.probe_ddr(client)
        self.assertEqual(res2["writers"]["gamma_writer"], "patched")
        self.assertEqual(res2["writers"]["lut3d_writer"], "stock")

    def test_probe_ddr_rejects_bad_oril_and_bad_signature(self) -> None:
        client = MockSenserClient()
        client.mem[4:8] = b"NOPE"
        with self.assertRaises(bringup.BringupError) as ctx:
            bringup.probe_ddr(client)
        self.assertIn("ORIL", str(ctx.exception))

        client2 = MockSenserClient()
        m_off, _ = bringup.WRITER_SIGNATURES["matrix_main_writer"]
        client2.mem[m_off + 10] ^= 0xFF
        with self.assertRaises(bringup.BringupError) as ctx2:
            bringup.probe_ddr(client2)
        self.assertIn("matrix_main_writer", str(ctx2.exception))

    def test_probe_ddr_rejects_unaligned_or_out_of_range_pa(self) -> None:
        client = MockSenserClient()
        with self.assertRaises(bringup.BringupError):
            bringup.probe_ddr(client, avcam_pa=0x83441004)
        with self.assertRaises(bringup.BringupError):
            bringup.probe_ddr(client, avcam_pa=0x10000000)

    def test_dump_ram_success_and_disconnect_cleanup(self) -> None:
        client = MockSenserClient(mem_size=0x25000)
        with tempfile.TemporaryDirectory() as td:
            out = pathlib.Path(td) / "dump.bin"
            res = bringup.dump_ram(client, out, size=0x25000, chunk_size=0x10000)
            self.assertEqual(res["size"], 0x25000)
            self.assertEqual(out.read_bytes(), bytes(client.mem))

            # Mid-transfer disconnect must not leave a partial file behind
            client.fail_on_read_at = bringup.AVCAM_DEFAULT_PA + 0x10000
            out2 = pathlib.Path(td) / "dump_fail.bin"
            with self.assertRaises(bringup.BringupError):
                bringup.dump_ram(client, out2, size=0x25000, chunk_size=0x10000)
            self.assertFalse(out2.exists())
            self.assertFalse(out2.with_suffix(".bin.part").exists())

    def test_shell_check_detects_nand_tmp_and_refusal(self) -> None:
        client = MockSenserClient()
        res = bringup.check_shell(client)
        self.assertTrue(res["tmp_is_nand"])

        client.refuse_shell = True
        with self.assertRaises(bringup.BringupError):
            bringup.check_shell(client)

    def test_nand_write_guard(self) -> None:
        with self.assertRaises(bringup.BringupError):
            bringup.check_remote_path_safe("/setting/env.txt")
        with self.assertRaises(bringup.BringupError):
            bringup.check_remote_path_safe("/system/foo")
        bringup.check_remote_path_safe("/tmp/rx100_isp_test")
        bringup.check_remote_path_safe("/setting/env.txt", allow_nand=True)

    def test_analyze_ram_dump_synthetic(self) -> None:
        buf = bytearray(bringup.AVCAM_DUMP_SIZE)
        buf[4:8] = bringup.ORIL_MAGIC
        # Seed active T selector = 0 (0xC3AA2448), matrix 0 = identity
        t_off = 0xC3AA2448 - bringup.AVCAM_VA_BASE
        struct.pack_into("<9h", buf, t_off + 0x48, 1024, 0, 0, 0, 1024, 0, 0, 0, 1024)
        # Seed a P struct pointing to W buffer 0xC3AB5138 with valid=1
        p_off = 0x700000
        struct.pack_into("<9h", buf, p_off + 0x0E, 1200, -100, -76, -50, 1124, -50, 0, -100, 1124)
        struct.pack_into("<IH", buf, p_off + 0x90, 0xC3AB5138, 1)
        # Seed a G struct
        g_off = 0x710000
        struct.pack_into("<96I", buf, g_off, *[min(1023, i * 10) for i in range(96)])
        struct.pack_into("<9I", buf, g_off + 0x180, 2, 2, 3, 4, 4, 4, 4, 3, 3)
        buf[g_off + 0xC71] = 2

        rep = bringup.analyze_ram_dump(bytes(buf))
        self.assertEqual(rep["active_T_va"], 0xC3AA2448)
        self.assertEqual(rep["matrices"][0]["row_sums"], [1024, 1024, 1024])
        self.assertEqual(len(rep["P_structs"]), 1)
        self.assertEqual(rep["P_structs"][0]["va"], bringup.AVCAM_VA_BASE + p_off)
        self.assertEqual(len(rep["G_structs"]), 1)
        self.assertEqual(rep["G_structs"][0]["mode"], 2)
        self.assertTrue(all(s["in_range"] for s in rep["lut_sources"]))


if __name__ == "__main__":
    unittest.main()
