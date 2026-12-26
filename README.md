# bionz-looks

In-camera Fujifilm-style film simulations and custom 3D LUT loader for **Sony CXD4132 (BIONZ)** cameras — starting with the **Sony Cyber-shot DSC-RX100 II (`DSC-RX100M2`, firmware v1.10)**.

> **Status: Live Hardware DDR/Shell Verified; ISP Register & Look Injection Pending Hardware Test.**
> **Safety Notice:** Do **not** stage `bionz_looks.so`, `/setting/env.txt`, or edits to `/setting/kemco.txt` on a camera yet. Start with read-only `tools/bringup.py probe-ddr` and `rx100_isp_test probe-ddr` over USB `serviceshell`. Note that `/tmp` on RX100 II is mounted on NAND VFAT (`/dev/nflasha7`), not RAM — clean up temporary files in `/tmp` after testing. **To undo any RAM patch, pull the battery** — the power switch may only suspend the camera (`warm.mode=2`) and keep patched RAM alive.

---

## Architecture

`bionz-looks` targets the CXD4132 CamCore Color Correction hardware SRAM directly in RAM (no `/system` or `/usr` firmware repacking):

- **96 × `u32` Piecewise 9-Segment Gamma SRAM** (`0xF4015300`) + 9 log2 knot-count registers (`0xF4015494`)
- **3×3 Q10 Color Matrix** — Stills/Main (`0xF401550C`) & Live View (`0xF401C308`), supporting `look × stock` matrix composition to preserve camera WB/sensor calibration
- **405-point (`5×9×9`) 8-bank Hardware 3D LUT SRAM** (`0xF4017000..0xF4017800`, `0x654` bytes, write-enable `0xF4015D40`, packed `dY[22:16] | dCb[14:8] | dCr[6:0]`)
- **Atomic 16-bit Thumb patching (`0x4770` `bx lr`)** with 32-byte writer signatures, `ORIL` header verification, pre-mapped rollback, stock SRAM snapshotting, multi-CPU cache flush, and full post-write readback of every word
- **Fresh stock snapshot before every look:** two matching reads, plausibility checks, and refusal if the ISP is idle or its gamma segment layout differs

Hardware map and open items: [`docs/RX100M2_HW_MAP.md`](docs/RX100M2_HW_MAP.md). Colour paths that bypass these patches: [`docs/H10_SOURCE_DESIGN.md`](docs/H10_SOURCE_DESIGN.md).

---

## Repository Layout

```text
bionz-looks/
├── docs/
│   ├── RX100M2_HW_MAP.md           # CXD4132 v1.10 ISP & hook map (static analysis)
│   ├── H10_SOURCE_DESIGN.md        # Paths that bypass the writer patches + RAM-dump parser
│   └── PERSISTENCE_DESIGN.md       # Why persistence is not implemented, and what it would take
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
│   ├── preview_blook.py            # Pure-Python `.blook` v2 decoder & UNCALIBRATED PNG/PPM previewer
│   ├── bringup.py                  # Host-side USB Service Mode probe, RAM dumper & H10 dump analyzer
│   ├── fetch_firmware.py           # Official Sony CDN v1.10 downloader, SHA-256 verifier & UFU carver
│   ├── check_elf.py                # Build-time verifier (2 PT_LOAD, DT_HASH, lazy bind, SoftVFP)
│   └── data/rx100m2_scatter.json   # 405-entry 8-bank hardware 3D LUT scatter map
├── presets/recipes.json            # 4 isolated hardware test presets + 5 Creative Style slot presets
└── tests/
    ├── test_cube_to_blook.py       # Compiler, companding & colour-math tests
    ├── test_preview_blook.py       # `.blook` decoder & preview renderer tests
    ├── test_bringup.py             # Mocked USB senser bring-up & H10 dump analyzer tests
    └── test_unicorn_isp.py         # Runs the ARMv6 binary against the real av-cam.bin (optional)
```

---

## Building Offline (macOS / Linux / Windows)

Requires **Python 3.8+** and **[Zig](https://ziglang.org/)** (zero-setup ARMv6 SoftVFP cross-compiler).

```bash
make test     # Run offline Python compiler & color-math tests
make          # Cross-compile ARMv6 binaries, verify ELF constraints, and compile presets
```

`tests/test_unicorn_isp.py` additionally needs `pip install unicorn`, a finished `make`, and your own unpacked v1.10 firmware (`RX100M2_AVCAM_BIN=/path/to/av-cam.bin` if it is not in `../unpacked`). It skips itself otherwise.

### Fetching Official v1.10 Firmware (Clean-Room)

Proprietary Sony firmware binaries are never committed to this repo. To download, SHA-256 verify, and carve `FirmwareData.dat` directly from Sony's official CDN:

```bash
python3 tools/fetch_firmware.py -o firmware_v110
```

### Previewing a Compiled `.blook` Offline

```bash
python3 tools/preview_blook.py build/LOOKS/slot_08.blook -o classic_chrome_preview.png
```

### Compiling Your Own `.cube` LUT

```bash
python3 tools/cube_to_blook.py cube my_fuji_lut.cube -o build/LOOKS/slot_08.blook --name "Classic Chrome"
```

Valid RX100 II Creative Style menu slots: `slot_02.blook`, `slot_07.blook`, `slot_08.blook`, `slot_09.blook`, `slot_12.blook` (slot `1` = Standard / always stock).

---

## Safe Hardware Bring-Up Order (Serviceshell Only)

`tools/bringup.py` is the host-side helper for this session (see its `--help`). The camera-side commands are listed here so each step can also be run by hand.

1. Connect the RX100 II over USB and open a live root shell via [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) (`pmca-console serviceshell`).
2. Push `build/rx100_isp_test` and `build/LOOKS/tests/*.blook` to `/tmp/` (RAM-only), then `chmod +x /tmp/rx100_isp_test`.
3. **DDR check.** Reads av-cam memory only, never ISP registers:
   ```sh
   /tmp/rx100_isp_test probe-ddr
   ```
   Stop unless it prints `DDR OK`.
4. **Does a detached process survive unplugging USB?** Touches no ISP registers:
   ```sh
   /tmp/rx100_isp_test run-detached-noop 20 30
   ```
   Unplug within 20 s, wait a minute, reconnect, read `/tmp/rx100_detached.log`. It must end in `clean exit`. If the log is gone, the camera rebooted on unplug and step 6 cannot work.
5. **ISP register check** (read-only):
   ```sh
   /tmp/rx100_isp_test probe-mmio
   ```
   In USB mode the ISP may have no clock, in which case the process dies right after `dying here = ISP clock-gated`. If the shell or camera hangs, pull the battery. Exit code 5 means the ISP is idle; both outcomes mean "use `run-detached`".
6. **One test look at a time**, with Live View running:
   ```sh
   /tmp/rx100_isp_test run-detached /tmp/test_01_gamma_invert.blook 30 30
   ```
   Within 30 s unplug USB and enter Live View; during the next 30 s watch the screen and shoot one frame. Stock settings are restored automatically. Reconnect and read `/tmp/rx100_detached.log`; it must end with `auto-restore: rc=0` and `exit code 0`. Repeat with `test_02`, `test_03`, `test_04`, and pull the battery if anything looks wrong afterwards.
7. If the ISP *is* accessible from the shell, `apply <file.blook>` and `restore` do the same interactively.
8. **Persistent loading (`bionz_looks.so`) is intentionally not supported.** See [`docs/PERSISTENCE_DESIGN.md`](docs/PERSISTENCE_DESIGN.md).

Exit codes: `0` ok, `1` usage/environment, `2` DDR or `.blook` verification failed, `3` apply/restore refused, `4` applied but readback differed, `5` stock snapshot rejected.

---

## Credits & Prior Art

- [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) & [`ma1co/fwtool.py`](https://github.com/ma1co/fwtool.py) — USB updater/service shell and FDAT firmware tooling.
- [`AlphaPrism-dev/prism-research`](https://github.com/AlphaPrism-dev/prism-research) (formerly `ivica00/bionz-x-research`) — BIONZ X ISP reverse engineering and runtime film-simulation methodology.
- [`voxivoid/recipe-lab-sony-pmca`](https://github.com/voxivoid/recipe-lab-sony-pmca) & [`voxivoid/a6000-qemu`](https://github.com/voxivoid/a6000-qemu) — A6000 CamCore CC gamma/matrix RAM-patching reference.

## License

MIT — clean-room research & code only; no Sony proprietary firmware files are included.
