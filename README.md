# bionz-looks

In-camera Fujifilm/Kodak film simulations, custom on-screen HUD & 13-look Film Picker menu, and custom `.cube` LUT compiler for **Sony CXD4132 (BIONZ)** cameras — **verified live on Sony Cyber-shot DSC-RX100 II (`DSC-RX100M2`, firmware v1.10)**.

> **Status: Verified Live on Hardware (Live View LCD + 20MP JPEGs, `bad=0`).**
> **Zero Brick Risk (100% RAM-Only):** `rx100_isp_test` never writes to `/system`, `/usr`, or `/setting`. All ISP register patches, OSD overlays, and button hooks live strictly in RAM. **To undo everything and return 100% to factory stock at any time, pull the battery for ~10 seconds** (note: the power switch may only warm-suspend via `warm.mode=2`).

<p align="center">
  <img src="docs/images/rx100m2_film_picker.jpg" alt="Custom BIONZ LOOKS 13-look Film Picker Menu running live on Sony RX100 II LCD" width="520" />
</p>

---

## Features

### 1. Custom On-Screen HUD, Scrollable Film Picker & Live Strength Control (`rx100_isp_test hud`)
Operated entirely with one hand in Live View — **without touching Sony's menus or flashing firmware**:
- **Short-tap `?` (Trash button):** Instant **Quick Shift** to the next film look + crisp top-center HUD pill badge (shows `"CLASSIC CHROME"` or `"CLASSIC CHROME 70%"`).
- **Hold `?` (~0.4s):** Rescans `/mnt/LOOKS` on your SD card and opens the translucent **BIONZ LOOKS** scrollable Film Picker Menu (up to **48 looks**):
  - **5-way Up / Down** or **Rear Control Wheel:** Instant `<1 ms` cursor glide + hold auto-repeat with `176 ms` apply debounce.
  - **5-way Left / Right** or **Front Lens Control Ring:** Dial **Look Strength (`10% – 100%`)** live — smoothly blends Gamma, 3×3 Color Matrix, and 405-point 3D LUT deltas against Stock Sony with a live orange strength bar!
  - **Center (OK):** Confirm look & strength and close menu.
  - **`?` / `MENU` / `Fn` / Half-shutter (`S1`):** Close menu cleanly.
- **Dynamic SD Card Look Loader (`/mnt/LOOKS/`):** Drop any custom `.cube`-compiled `.blook` files into `/LOOKS/` on your SD card — they automatically appear in the picker with a cyan `SD` badge (plus `3D` badge for 3D LUT looks) the next time you hold `?`!
- **Smart Context Awareness:** Automatically disarms in Sony's `MENU`, `Playback` (so Trash deletes photos normally in Gallery), and `USB` screens.
- **Flicker-Free 60 Hz OSD Overlay:** Renders into off-screen RGBA4444 shadow buffers and runs dense 8×8 band-healing sync across both `/dev/stream` OSD planes so blinking Sony Live View icons never punch holes through the menu.
- **SRAM Self-Healing:** Automatically re-applies your active look & strength after wake from sleep or returning from Playback.

### 2. Live Creative Style Menu Watcher (`rx100_isp_test watch`)
Alternative mode that polls Sony's built-in Creative Style setting (`0x01070175`) via `/usr/bin/bk.elf` and maps each built-in style (`Vivid`, `Portrait`, `Landscape`, `Sunset`, `B&W`) to a custom `.blook` preset (`Standard` restores stock Sony).

### 3. 12 Calibrated Film Simulation Presets (with Hue-Selective 405-Point 3D LUTs)
All 10 color film presets combine a custom 9-segment Gamma curve, calibrated 3×3 Q10 Color Matrix (pre-composed against the RX100 II's live stock Standard matrix `[1252, -257, 29; -98, 1227, -105; 37, -256, 1244]`), and a **405-point (`5×9×9`) hue-selective hardware 3D LUT** (`0xF4017000`, verified `bad=0` live on RX100 II):

| Menu # | Slot File | Look Name | Character |
| :---: | :--- | :--- | :--- |
| 0 | *(stock)* | **STOCK SONY** | Factory RX100 II color & tone curve |
| 1 | `slot_08.blook` | **CLASSIC CHROME** | Muted cyan-blues, deep shadows, warm matte highlights |
| 2 | `slot_09.blook` | **CLASSIC CUBAN NEG** | Warm amber-gold highlights, rich red-rust shadows, punchy contrast |
| 3 | `slot_07.blook` | **KODAK PORTRA 400** | Warm golden skin tones, pastel greens, gentle highlight roll-off |
| 4 | `slot_06.blook` | **KODAK GOLD 200** | Sunny nostalgic warmth, golden yellows, vintage consumer-film curve |
| 5 | `slot_02.blook` | **FUJI VELVIA 50** | Vivid slide-film saturation, deep emerald greens & cobalt skies |
| 6 | `slot_04.blook` | **FUJI PRO 400H** | Airy pastel-cyan highlights, soft low-contrast wedding-film palette |
| 7 | `slot_05.blook` | **CINESTILL 800T** | Tungsten cool-teal shadows with warm amber highlights |
| 8 | `slot_10.blook` | **FUJI ETERNA** | Low-contrast, desaturated cinema-flat look for grading / moody scenes |
| 9 | `slot_11.blook` | **KODACHROME 64** | Classic archival reds, crisp micro-contrast, deep blacks |
| 10 | `slot_03.blook` | **FUJI PROVIA 100F** | Balanced natural slide film with crisp neutral tone curve |
| 11 | `slot_12.blook` | **FUJI ACROS 100 BW** | High-contrast monochrome with deep blacks and crisp midtones |
| 12 | `slot_13.blook` | **ILFORD HP5 WARM** | Classic warm-toned silver-gelatin B&W with open shadows |

---

## Architecture

`bionz-looks` patches the CXD4132 CamCore Color Correction hardware SRAM directly in RAM (zero firmware repacking):

- **96 × `u32` Piecewise 9-Segment Gamma SRAM** (`0xF4015300`) + 9 log2 knot-count registers (`0xF4015494`)
- **3×3 Q10 Color Matrix** — Stills/Main (`0xF401550C`) & Live View (`0xF401C308`), supporting both direct calibrated matrices and `look × stock` composition
- **405-point (`5×9×9`) 8-bank Hardware 3D LUT SRAM** (`0xF4017000..0xF4017800`, `0x654` bytes, write-enable `0xF4015D40`, packed `dY[22:16] | dCb[14:8] | dCr[6:0]`)
- **Atomic 16-bit Thumb Writer Patching (`0x4770` `bx lr`)** with 32-byte writer signatures, `ORIL` header verification, pre-mapped rollback, fresh stock SRAM snapshotting, multi-CPU cache flush, and full post-write readback of every word
- **Direct OSD & VIPT-Coherent Input Engine:** Double-buffered `640×480` `RGBA4444` `/dev/stream` overlay (`0x866F0000`, `0x86786000`) + ARM11 MPCore VIPT cache-color-matched `InfraInput` per-key inhibit (`libObj.so + 0x00FBB9A0`)

Deep-dive hardware notes: [`docs/RX100M2_HW_MAP.md`](docs/RX100M2_HW_MAP.md) · [`docs/H10_SOURCE_DESIGN.md`](docs/H10_SOURCE_DESIGN.md) · [`docs/PERSISTENCE_DESIGN.md`](docs/PERSISTENCE_DESIGN.md).

---

## Quick Start (Build & Deploy to RX100 II)

Requires **Python 3.8+**, **[Zig](https://ziglang.org/)** (zero-setup ARMv6 SoftVFP cross-compiler), and [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) (for USB Service Mode).

### 1. Build & Verify Offline
```bash
make          # Cross-compile ARMv6 binaries, verify ELF constraints, and build 12 film looks
make test     # Run unit tests (and optional Unicorn ARMv6 emulation suite)
```

### 2. Deploy to RX100 II over USB (One Command)
Put your RX100 II in **USB Connection: Mass Storage**, plug in USB, and run:
```bash
sudo python3 tools/deploy_hud.py --pmca-dir ../Sony-PMCA-RE
```
This stops any previous instance, uploads `build/rx100_isp_test` and all 12 `build/LOOKS/slot_*.blook` presets to `/tmp/`, and launches the Custom HUD & Film Picker daemon. Unplug USB and start shooting!

- Switch to Creative Style watcher mode: `sudo python3 tools/deploy_hud.py --pmca-dir ../Sony-PMCA-RE --mode watch`
- Stop daemon & restore factory stock: `sudo python3 tools/deploy_hud.py --pmca-dir ../Sony-PMCA-RE --stop`

> **Tip:** Set your RX100 II Mode Dial to **`P`**, **`A`**, **`S`**, or **`M`** (not `Superior Auto / iAuto+`) and Creative Style to **`Standard`** for single-frame shutter response and neutral base colors.

---

## Offline Tools

### Compile Your Own `.cube` 3D LUT
```bash
python3 tools/cube_to_blook.py cube my_fuji_lut.cube -o build/LOOKS/slot_08.blook --name "My Look"
```

### Preview a Compiled `.blook` Offline
```bash
python3 tools/preview_blook.py build/LOOKS/slot_08.blook -o classic_chrome_preview.png
```

### Fetch Official Sony v1.10 Firmware (Clean-Room)
Proprietary Sony firmware binaries are never committed to this repo. To download, SHA-256 verify, and carve `FirmwareData.dat` directly from Sony's official CDN:
```bash
python3 tools/fetch_firmware.py -o firmware_v110
```

`tests/test_unicorn_isp.py` automatically runs the real ARMv6 `rx100_isp_test` binary inside Unicorn against your unpacked v1.10 `av-cam.bin` (`RX100M2_AVCAM_BIN=/path/to/av-cam.bin` if not in `../unpacked`), skipping cleanly otherwise.

---

## Camera CLI (`rx100_isp_test`)

| Subcommand | Description |
| :--- | :--- |
| `hud [avcam_pa]` | Launch Custom On-Screen HUD & 13-Look Film Picker daemon (`/tmp/bionz_hud.log`) |
| `watch [avcam_pa]` | Launch built-in Creative Style menu watcher daemon (`/tmp/bionz_watch.log`) |
| `stop [avcam_pa]` | Stop running daemon, release all key inhibits, clear OSD, and restore stock ISP |
| `probe-ddr [avcam_pa]` | Read-only check of `av-cam.bin` `ORIL` header + 4 × 32-byte writer signatures |
| `probe-mmio [avcam_pa]` | Read-only live ISP register probe & stock snapshot capture |
| `apply <file.blook>` | Apply a single `.blook` v2 file directly to ISP SRAM with readback verification |
| `restore [avcam_pa]` | Un-patch all writers and restore stock ISP SRAM snapshot |
| `run-detached <blook> <delay_s> <dur_s>` | Timed test apply + auto-restore after unplugging USB |

Exit codes: `0` ok, `1` usage/environment, `2` DDR or `.blook` verification failed, `3` apply/restore refused, `4` applied but readback differed, `5` stock snapshot rejected.

---

## Repository Layout

```text
bionz-looks/
├── docs/
│   ├── RX100M2_HW_MAP.md           # Verified CXD4132 v1.10 ISP, OSD & InfraInput hardware map
│   ├── H10_SOURCE_DESIGN.md        # Alternate color paths & DDR source-table parser
│   └── PERSISTENCE_DESIGN.md       # Why persistent flash hooks are intentionally omitted
├── include/
│   ├── blook_format.h              # Shared 2,144-byte `.blook` v2 format + range/CRC32 validation
│   └── cxd4132_isp.h               # RX100 II v1.10 MMIO addresses & 32-byte writer signatures
├── src/
│   ├── linux_eabi_sys.h            # Zero-libc ARM Linux 2.6.29 raw syscalls + ARMv6 barriers
│   ├── isp_engine.h                # Fail-closed RAM-only ISP verify/snapshot/apply/restore
│   ├── osd_hud.h                   # Zero-flicker 640×480 RGBA4444 shadow-buffer HUD & 60 Hz band-heal
│   ├── rx100_input.h               # VIPT-cache-coherent InfraInput button reader & per-key inhibitor
│   ├── rx100_isp_test.c            # Standalone static ARMv6 CLI, HUD picker & Creative Style watcher
│   ├── bionz_looks.c               # Experimental 2-segment LD_PRELOAD `.so` (do not stage persistently)
│   ├── sonyld_2seg.ld              # 2-PT_LOAD linker script required by Sony's /lib/libsonyld.so
│   └── libsonydl_stub.c            # Link-time stub for DT_NEEDED libsonydl.so
├── tools/
│   ├── deploy_hud.py               # One-command USB Service Mode deployer (HUD / watcher / stop)
│   ├── bringup.py                  # Low-level USB Service Mode probe, RAM dumper & H10 analyzer
│   ├── cube_to_blook.py            # Pure-Python `.cube` 3D LUT & recipe -> `.blook` v2 compiler
│   ├── preview_blook.py            # Pure-Python `.blook` v2 decoder & PNG/PPM previewer
│   ├── fetch_firmware.py           # Official Sony CDN v1.10 downloader, SHA-256 verifier & UFU carver
│   ├── check_elf.py                # Build-time ELF verifier (2 PT_LOAD, DT_HASH, lazy bind, SoftVFP)
│   └── data/rx100m2_scatter.json   # 405-entry 8-bank hardware 3D LUT scatter map
├── presets/recipes.json            # 12 calibrated film simulation looks + 4 hardware test presets
└── tests/
    ├── test_cube_to_blook.py       # Compiler, companding & color-math tests
    ├── test_preview_blook.py       # `.blook` decoder & preview renderer tests
    ├── test_bringup.py             # Mocked USB senser bring-up & H10 dump analyzer tests
    └── test_unicorn_isp.py         # Runs real ARMv6 binary against v1.10 av-cam.bin in Unicorn
```

---

## Credits & Prior Art

- [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE) & [`ma1co/fwtool.py`](https://github.com/ma1co/fwtool.py) — USB updater/service shell and FDAT firmware tooling.
- [`AlphaPrism-dev/prism-research`](https://github.com/AlphaPrism-dev/prism-research) (formerly `ivica00/bionz-x-research`) — BIONZ X ISP reverse engineering and runtime film-simulation methodology.
- [`voxivoid/recipe-lab-sony-pmca`](https://github.com/voxivoid/recipe-lab-sony-pmca) & [`voxivoid/a6000-qemu`](https://github.com/voxivoid/a6000-qemu) — A6000 CamCore CC gamma/matrix RAM-patching reference.

## License

MIT — clean-room research & code only; no Sony proprietary firmware files are included.
