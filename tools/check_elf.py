#!/usr/bin/env python3
"""Verify compiled ARMv6 ELF binaries satisfy Sony CXD4132 / libsonyld.so constraints."""

from __future__ import annotations

import pathlib
import struct
import sys

EF_ARM_ABI_FLOAT_HARD = 0x00000400


def parse_elf(path: pathlib.Path):
    d = path.read_bytes()
    if d[:4] != b"\x7fELF" or d[4] != 1 or d[5] != 1:
        raise AssertionError(f"{path}: not 32-bit little-endian ELF")
    e_type, e_machine, _, _, e_phoff, e_shoff, e_flags = struct.unpack_from("<HHIIIII", d, 16)
    e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHHHH", d, 42)
    assert e_machine == 40, f"{path}: expected EM_ARM (40), got {e_machine}"
    assert (e_flags & EF_ARM_ABI_FLOAT_HARD) == 0, f"{path}: hard-float flag set (must be SoftVFP)"

    loads = []
    for i in range(e_phnum):
        p_type, p_off, p_va, p_pa, p_fsz, p_msz, p_flags, p_align = struct.unpack_from(
            "<8I", d, e_phoff + i * e_phentsize
        )
        if p_type == 1:
            loads.append((p_off, p_va, p_fsz, p_msz, p_flags))

    shstr_off = struct.unpack_from("<I", d, e_shoff + e_shstrndx * e_shentsize + 16)[0]
    secs = {}
    for i in range(e_shnum):
        sh_name, sh_type, sh_flags, sh_addr, sh_off, sh_size, sh_link, sh_info, sh_align, sh_entsize = (
            struct.unpack_from("<10I", d, e_shoff + i * e_shentsize)
        )
        name = d[shstr_off + sh_name :].split(b"\x00", 1)[0].decode(errors="ignore")
        secs[name] = (sh_addr, sh_off, sh_size, sh_entsize)

    return d, e_type, e_flags, loads, secs


def check_sonyld_so(path: pathlib.Path) -> None:
    d, e_type, e_flags, loads, secs = parse_elf(path)
    assert e_type == 3, f"{path}: expected ET_DYN (3), got {e_type}"
    assert len(loads) == 2, f"{path}: sonyld.so requires exactly 2 PT_LOAD segments, got {len(loads)}: {loads}"
    assert loads[0][0] == 0 and loads[0][1] == 0 and loads[0][4] == 5, (
        f"{path}: PT_LOAD[0] must be RX at off=0, va=0; got {loads[0]}"
    )
    assert loads[1][4] == 6, f"{path}: PT_LOAD[1] must be RW (flags=6); got {loads[1]}"

    assert ".dynamic" in secs and ".dynstr" in secs, f"{path}: missing .dynamic/.dynstr"
    dyn_off, dyn_sz = secs[".dynamic"][1], secs[".dynamic"][2]
    dstr_off = secs[".dynstr"][1]
    tags = []
    needed = []
    for i in range(0, dyn_sz, 8):
        tag, val = struct.unpack_from("<II", d, dyn_off + i)
        if tag == 0:
            break
        tags.append((tag, val))
        if tag == 1:
            needed.append(d[dstr_off + val :].split(b"\x00", 1)[0].decode())

    assert any(t == 4 for t, _ in tags), f"{path}: missing SysV DT_HASH (tag 4)"
    assert not any(t == 24 for t, _ in tags), f"{path}: forbidden DT_BIND_NOW"
    assert not any(t == 30 and (v & 8) for t, v in tags), f"{path}: forbidden DF_BIND_NOW"
    assert not any(t == 0x6FFFFFFB and (v & 1) for t, v in tags), f"{path}: forbidden DF_1_NOW"
    assert needed == ["libsonydl.so"], f"{path}: expected DT_NEEDED=['libsonydl.so'], got {needed}"
    print(f"OK {path}: 2 PT_LOAD (RX@0 + RW), DT_HASH, lazy binding, DT_NEEDED={needed}, flags=0x{e_flags:08x}")


def check_static_exe(path: pathlib.Path) -> None:
    _, e_type, e_flags, loads, secs = parse_elf(path)
    assert e_type == 2, f"{path}: expected ET_EXEC (2), got {e_type}"
    assert ".dynamic" not in secs, f"{path}: expected statically linked executable"
    assert len(loads) >= 1, f"{path}: no PT_LOAD segments"
    print(f"OK {path}: static ARMv6 SoftVFP ET_EXEC ({len(loads)} PT_LOAD), flags=0x{e_flags:08x}")


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        print("Usage: check_elf.py <rx100_isp_test> <bionz_looks.so> [bionz_im_launcher]", file=sys.stderr)
        sys.exit(2)
    check_static_exe(pathlib.Path(sys.argv[1]))
    check_sonyld_so(pathlib.Path(sys.argv[2]))
    if len(sys.argv) == 4:
        check_static_exe(pathlib.Path(sys.argv[3]))
