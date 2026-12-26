# bionz-looks

In-camera Fujifilm-style film simulations and custom 3D LUT loader for **Sony CXD4132 (BIONZ)** cameras — starting with the **Sony Cyber-shot DSC-RX100 II (`DSC-RX100M2`, firmware v1.10)**.

> **Status: Offline RE & Build Complete — Awaiting First Physical Hardware Probe.**
> Hardware register addresses, 3D LUT SRAM encoding, and `LD_PRELOAD` boot paths are verified from static disassembly of `DSC-RX100M2` v1.10 firmware. Hardware tests have **not** yet been run on a physical camera.

---

## How It Works (Runtime Mod — Not a Custom ROM)

`bionz-looks` does **not** re-flash `/system` or `/usr` NAND partitions.

1. **Zero-flash boot hook:** Sony’s `/sbin/init` (`set_oreore_env`) reads `/setting/env.txt` from the writable VFAT `/setting` partition before launching `im.elf`, allowing `LD_PRELOAD=/setting/bionz_looks.so` with Sony’s stock firmware untouched.
2. **Native quick-switch UX:** `bionz_looks.so` interposes `WrapperCreativeStyle::setCreativeStyle` in `wrapperCreativeStyle.so`. Bind **Creative Style** to the RX100 II’s front **Control Ring** or **`Fn` button** to turn the lens ring into a physical film-simulation dial.
3. **Hardware ISP injection (RAM-only):** Selecting a Creative Style loads `/mnt/LOOKS/slot_XX.blook` from the SD card, verifies the 16-byte safety signatures of `av-cam.bin`’s four hardware writers in DDR, patches them to Thumb `bx lr` (`0x70 0x47`), and writes directly to CXD4132’s CamCore CC hardware SRAM:
   - **96 × `u32` 1D Gamma SRAM** (`0xF4015300`)
   - **3×3 Q10 Color Matrix** — Stills/Main (`0xF401550C`) & Live View (`0xF401C308`)
   - **405-point (`5×9×9`) 8-bank Hardware 3D LUT SRAM** (`0xF4017000..0xF4017800`, `0x654` bytes, write-enable `0xF4015D40`)
4. **Instant revert:** Switching back to **Standard** (or powering off) restores stock writers cleanly. Deleting `/setting/env.txt` removes the mod completely.

Full verified hardware register map and disassembly notes: [`docs/RX100M2_HW_MAP.md`](docs/RX100M2_HW_MAP.md).

---

## Repository Layout

```text
bionz-looks/
├── docs/RX100M2_HW_MAP.md          # Verified CXD4132 v1.10 ISP & hook map
├── include/
│   ├── blook_format.h              # Shared 2,108-byte `.blook` v1 format + CRC32
│   └── cxd4132_isp.h               # RX100 II v1.10 MMIO addresses & 16-byte writer sigs
├── src/
│   ├── linux_eabi_sys.h            # Zero-libc ARM Linux 2.6.29 raw syscalls
│   ├── isp_engine.h                # Fail-closed RAM-only ISP verify/patch/apply/restore
│   ├── rx100_isp_test.c            # Standalone CLI probe & RAM tester (serviceshell)
│   └── bionz_looks.c               # LD_PRELOAD `.so` hooking WrapperCreativeStyle
├── tools/
│   ├── cube_to_blook.py            # Pure-Python `.cube` 3D LUT & recipe -> `.blook` compiler
│   └── data/rx100m2_scatter.json   # 405-entry 8-bank hardware 3D LUT scatter map
├── presets/recipes.json            # Starter film-simulation presets + invert test
└── tests/test_cube_to_blook.py     # Offline unit tests
```

---

## Building Offline (macOS / Linux / Windows)

Requires **Python 3.8+** and **[Zig](https://ziglang.org/)** (used as a zero-setup ARMv6 SoftVFP cross-compiler).

```bash
make test     # Run offline Python compiler & format tests
make          # Cross-compile ARMv6 build/rx100_isp_test, build/bionz_looks.so, and build/LOOKS/*.blook
```

### Compiling Your Own `.cube` LUT

```bash
python3 tools/cube_to_blook.py cube my_fuji_lut.cube -o build/LOOKS/slot_08.blook --name "Classic Chrome"
```

---

## First Physical Hardware Test Plan (Read-Only First!)

1. Connect the RX100 II over USB and open a live root shell via [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) (`pmca-console serviceshell`).
2. Push `build/rx100_isp_test` and `build/LOOKS/00_test_invert.blook` to `/tmp/`.
3. **Run read-only probe first** (writes zero bytes):
   ```sh
   chmod +x /tmp/rx100_isp_test
   /tmp/rx100_isp_test probe
   ```
   Confirm all 4 writer signatures print `OK (stock v1.10)`. If `av-cam.bin` is loaded at a different physical base than `0x83441000`, inspect `/proc/iomem` and pass the base as `rx100_isp_test probe 0xXXXXXXXX`.
4. **Test RAM-only ISP injection** (reverts on `restore` or battery pull):
   ```sh
   /tmp/rx100_isp_test apply /tmp/00_test_invert.blook
   # Verify Live View + captured JPEG invert cleanly, then:
   /tmp/rx100_isp_test restore
   ```
5. Only after `probe`, `apply`, and `restore` are confirmed on hardware, stage `bionz_looks.so` onto `/setting/` with `/setting/env.txt` (`LD_PRELOAD=/setting/bionz_looks.so`) and `warm.mode=0` in `/setting/kemco.txt`.

---

## Credits & Prior Art

- [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) & [`ma1co/fwtool.py`](https://github.com/ma1co/fwtool.py) — USB updater/service shell and FDAT firmware tooling.
- [`AlphaPrism-dev/prism-research`](https://github.com/AlphaPrism-dev/prism-research) (formerly `ivica00/bionz-x-research`) — BIONZ X ISP reverse engineering and runtime film-simulation methodology.
- [`voxivoid/recipe-lab-sony-pmca`](https://github.com/voxivoid/recipe-lab-sony-pmca) & [`voxivoid/a6000-qemu`](https://github.com/voxivoid/a6000-qemu) — A6000 CamCore CC gamma/matrix RAM-patching reference.

## License

MIT — clean-room research & code only; no Sony proprietary firmware files are included.
