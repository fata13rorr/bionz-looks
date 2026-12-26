# bionz-looks

In-camera Fujifilm-style film simulations and custom 3D LUT loader for **Sony CXD4132 (BIONZ)** cameras — starting with the **Sony Cyber-shot DSC-RX100 II (`DSC-RX100M2`, firmware v1.10)**.

> **Status: Offline RE & Hardened Prototype — Not Yet Tested on Physical Hardware.**
> **Safety Notice:** Do **not** stage `bionz_looks.so`, `/setting/env.txt`, or edits to `/setting/kemco.txt` on a camera yet. Start strictly with the read-only `rx100_isp_test probe` over USB `serviceshell`.

---

## Architecture

`bionz-looks` targets the CXD4132 CamCore Color Correction hardware SRAM directly in RAM (no `/system` or `/usr` firmware repacking):

- **96 × `u32` Piecewise 9-Segment Gamma SRAM** (`0xF4015300`) + 9 log2 knot-count registers (`0xF4015494`)
- **3×3 Q10 Color Matrix** — Stills/Main (`0xF401550C`) & Live View (`0xF401C308`), supporting `look × stock` matrix composition to preserve camera WB/sensor calibration
- **405-point (`5×9×9`) 8-bank Hardware 3D LUT SRAM** (`0xF4017000..0xF4017800`, `0x654` bytes, write-enable `0xF4015D40`, packed `dY[22:16] | dCb[14:8] | dCr[6:0]`)
- **Atomic 16-bit Thumb patching (`0x4770` `bx lr`)** with 32-byte writer signatures, `ORIL` header verification, pre-mapped rollback, stock SRAM snapshotting, multi-CPU cache flush, and post-write MMIO readback verification

Full hardware map and known open items: [`docs/RX100M2_HW_MAP.md`](docs/RX100M2_HW_MAP.md).

---

## Repository Layout

```text
bionz-looks/
├── docs/RX100M2_HW_MAP.md          # Verified CXD4132 v1.10 ISP & hook map
├── include/
│   ├── blook_format.h              # Shared 2,144-byte `.blook` v2 format + range/CRC32 validation
│   └── cxd4132_isp.h               # RX100 II v1.10 MMIO addresses & 32-byte writer sigs
├── src/
│   ├── linux_eabi_sys.h            # Zero-libc ARM Linux 2.6.29 raw syscalls + ARMv6 barriers
│   ├── isp_engine.h                # Fail-closed RAM-only ISP verify/snapshot/apply/restore
│   ├── rx100_isp_test.c            # Standalone static ARMv6 CLI probe & RAM tester
│   ├── bionz_looks.c               # Experimental 2-segment LD_PRELOAD `.so` (do not stage persistently yet)
│   ├── sonyld_2seg.ld              # 2-PT_LOAD linker script required by Sony's /lib/libsonyld.so
│   └── libsonydl_stub.c            # Link-time stub for DT_NEEDED libsonydl.so
├── tools/
│   ├── cube_to_blook.py            # Pure-Python `.cube` 3D LUT & recipe -> `.blook` v2 compiler
│   ├── check_elf.py                # Build-time verifier (2 PT_LOAD, DT_HASH, lazy bind, SoftVFP)
│   └── data/rx100m2_scatter.json   # 405-entry 8-bank hardware 3D LUT scatter map
├── presets/recipes.json            # 4 isolated hardware test presets + 5 Creative Style slot presets
└── tests/test_cube_to_blook.py     # Offline unit tests
```

---

## Building Offline (macOS / Linux / Windows)

Requires **Python 3.8+** and **[Zig](https://ziglang.org/)** (zero-setup ARMv6 SoftVFP cross-compiler).

```bash
make test     # Run offline Python compiler & color-math tests
make          # Cross-compile ARMv6 binaries, verify ELF constraints, and compile presets
```

### Compiling Your Own `.cube` LUT

```bash
python3 tools/cube_to_blook.py cube my_fuji_lut.cube -o build/LOOKS/slot_08.blook --name "Classic Chrome"
```

Valid RX100 II Creative Style menu slots: `slot_02.blook`, `slot_07.blook`, `slot_08.blook`, `slot_09.blook`, `slot_12.blook` (slot `1` = Standard / always stock).

---

## Safe Hardware Bring-Up Order (Serviceshell Only)

1. Connect the RX100 II over USB and open a live root shell via [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) (`pmca-console serviceshell`).
2. Push `build/rx100_isp_test` and `build/LOOKS/tests/*.blook` to `/tmp/` (RAM-only).
3. **Run read-only `probe` first** (writes zero bytes to hardware; saves stock snapshot to `/tmp/rx100_stock_isp.bin`):
   ```sh
   chmod +x /tmp/rx100_isp_test
   /tmp/rx100_isp_test probe
   ```
   Confirm `ORIL header: OK`, all 4 writer 32-byte signatures print `OK`, and save the printed `GammaSegs`, `Gamma`, `MainMatrix`, `LVMatrixRaw`, and `LUT3D` values for calibration.
4. **Test one ISP block at a time** (and run `restore` after each):
   ```sh
   /tmp/rx100_isp_test apply /tmp/test_01_gamma_invert.blook
   /tmp/rx100_isp_test restore

   /tmp/rx100_isp_test apply /tmp/test_02_matrix_main_swaprb.blook
   /tmp/rx100_isp_test restore

   /tmp/rx100_isp_test apply /tmp/test_03_matrix_lv_swaprb.blook
   /tmp/rx100_isp_test restore

   /tmp/rx100_isp_test apply /tmp/test_04_lut3d_shift.blook
   /tmp/rx100_isp_test restore
   ```
5. **Persistent boot hooking (`bionz_looks.so`) is intentionally disabled in this guide** until RAM-only hardware tests pass and a tested recovery mechanism (one-shot arm flag + boot-failure counter + verified USB recovery) is implemented.

---

## Credits & Prior Art

- [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) & [`ma1co/fwtool.py`](https://github.com/ma1co/fwtool.py) — USB updater/service shell and FDAT firmware tooling.
- [`AlphaPrism-dev/prism-research`](https://github.com/AlphaPrism-dev/prism-research) (formerly `ivica00/bionz-x-research`) — BIONZ X ISP reverse engineering and runtime film-simulation methodology.
- [`voxivoid/recipe-lab-sony-pmca`](https://github.com/voxivoid/recipe-lab-sony-pmca) & [`voxivoid/a6000-qemu`](https://github.com/voxivoid/a6000-qemu) — A6000 CamCore CC gamma/matrix RAM-patching reference.

## License

MIT — clean-room research & code only; no Sony proprietary firmware files are included.
