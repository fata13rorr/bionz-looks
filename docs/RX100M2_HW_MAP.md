# Sony DSC-RX100M2 (v1.10) Color Pipeline & Hook Map

Verified by static disassembly of `Update_DSCRX100M2V110.exe` (SHA-256 `0621fe4cce53c80497fbae3647ed6da1b621c9b12d6c423a4100f3271d630e5f`), unpacked via `ma1co/fwtool.py`.

> **Unverified runtime assumptions:** `/dev/mem` accessibility, the SD card `/mnt` mount path, and the exact physical load address of `av-cam.bin` (`0x83441000` candidate) are **not yet proven on a physical camera**. Verify via read-only `rx100_isp_test probe` first.

## 1. Platform Summary

- **SoC:** CXD4132 (3x ARM11 MPCore, ARMv6 SoftVFP, unsigned AES-128 FDAT)
- **Model ID:** `0x32020010`
- **OS:** Linux `2.6.29.6-rt24-alp_nl` (`vmlinux.bin`, rootfs `/usr` cramfs on `/dev/nflasha8`, writable NAND VFAT `/setting` on `/dev/nflasha2`) + µITRON RTOS (`av-cam.bin`, ORIL image linked at `VA 0xC3441000`, size `0x627188`)
- **PlayMemories Camera Apps / Android:** None

## 2. Dynamic Linker & Boot Hook Findings (`sonyld.so`, `init`, `bootin.elf`)

- **`/lib/libsonyld.so` constraints (`0x29a0`):**
  - Strictly requires **exactly 2 `PT_LOAD` segments** (`RX` at `va=0` + `RW`). More segments abort with `"wrong number of segments"`.
  - Requires SysV `DT_HASH` and lazy binding (no `DT_BIND_NOW`), with `DT_NEEDED libsonydl.so` for `dlopen`/`dlsym`.
  - A failed `LD_PRELOAD` is **fatal** (`0x5ad4` -> `0x56a4`) for every process that inherits it (`bootin.elf`, shell, `im.elf`).
- **`/sbin/init` (`set_oreore_env` at `0x9c80`):**
  - `/setting/env.txt` is **only read if `/setting/mode/dmode` opens** (`0x8c60`, `0x9184`). `bootin.elf` also parses `dmode` (`3` = normal boot; `0`/`1`/`2` stop before UI).
  - `/setting` (`/dev/nflasha2`) **is NAND flash**, not RAM—changes persist across power-off.
  - `/setting/kemco.txt` contains `init=`, `root=`, `memrsv`, and `exception.reboot=1` alongside `warm.mode=2`.
- **Safety gate:** Do **not** stage `bionz_looks.so`, `/setting/env.txt`, or `kemco.txt` edits persistently until RAM-only `rx100_isp_test` works AND a proven recovery path (one-shot arm flag + boot-failure counter + verified USB recovery) is built.

## 3. Hardware ISP Register Map (`av-cam.bin`, CamCore CC Base `0xF4000000`)

Register offsets match BIONZ X (`CXD90014` / A6000) identically, shifted from `0xF3200000` to `0xF4000000`.

| Block | MMIO Physical Address | Size / Format | Primary Writer VA (`av-cam.bin` off) | Notes |
| :--- | :--- | :--- | :--- | :--- |
| **Gamma SRAM** | `0xF4015300` | `0x180` B (`96 x u32`, 10-bit out) | `0xC3785F94` (`0x344F94`) | 9 piecewise log2 segments over 11-bit input |
| **Gamma Control** | `0xF4015480` | `+0x00, +0x04, +0x08, +0x38` | `0xC3785F80` (`0x344F80`) | Control regs |
| **Gamma Segment Counts** | `0xF4015494` | `9 x u32` log2 knot counts | `0xC3785F94` (`0x344F94`) | Stock `(2,2,3,4,4,4,4,3,3)`, starts `(0,8,16,32,64,128,256,512,1024)` |
| **3x3 Color Matrix (Main/Still)** | `0xF401550C` | 3 ctrl regs at `+0x00..+08`, `9 x s16` Q10 as `u32` at `+0x0C..+2C` | `0xC35795F4` (`0x1385F4`) | May hold sensor/WB matrix; compose `look x stock` |
| **3x3 Color Matrix (Live View)** | `0xF401C308..+1C` | Packed 13-bit signed 3x3 matrix | `0xC3578388` (`0x137388`) | 2 regs per row: `(c0<<16)\|c1`, `(c2<<16)` |
| **3D LUT Status / Write Enable** | `0xF4015D00..28` / `0xF4015D40` | Write `1` to `0xF4015D40` before bank writes, `0` after | `0xC34A2DF8` (`0x061DF8`) | Always clear WEN=0 on exit |
| **3D LUT SRAM (8 Banks)** | `0xF4017000..7800` | `0x654` B (`405 x u32`) across 8 banks | `0xC34A2DF8` (`0x061DF8`) | Called via `0xC34E85B8` (`CamCore Change 3D-Lut`) |

### Alternate Firmware Write Paths (Known Bypass Risk — H10)

The four primary writers above do not cover every hardware path:
- **Gamma mode 9:** `0xC35785C8` writes `0xF401C700` and `0xF401C800`.
- **Context byte `+5` set:** Matrix routes through `0xC357A524`, and the 3D LUT copies through a staging buffer at `0xC34E8626`.

Verify during hardware testing whether Live View and saved JPEGs both reflect the patched tables under normal P/A/S/M shooting; if not, cover these paths or patch the source tables in RAM.

### 3D LUT Hardware Encoding (`Create3DLUT` at `0xC37DBB2C`)

- **Lattice dimensions:** `5 (Y) x 9 (Cb) x 9 (Cr) = 405` points (`0x654` = `1620` bytes total).
- **Scatter table:** `VA 0xC3A01C6A` (`av-cam.bin` offset `0x5C0C6A`, `405 x u16`, extracted to `tools/data/rx100m2_scatter.json`). Verified bijection onto `0..404`:
  ```c
  uint16_t slot = scatter[y * 81 + cb * 9 + cr];
  ```
- **8 hardware SRAM banks** (contiguous word index `0..404`):
  - Bank 0: `0xF4017000`, `75` words (`0x12C` B), slots `0..74`
  - Bank 1: `0xF4017200`, `60` words (`0x0F0` B), slots `75..134`
  - Bank 2: `0xF4017300`, `60` words (`0x0F0` B), slots `135..194`
  - Bank 3: `0xF4017400`, `48` words (`0x0C0` B), slots `195..242`
  - Bank 4: `0xF4017500`, `50` words (`0x0C8` B), slots `243..292`
  - Bank 5: `0xF4017600`, `40` words (`0x0A0` B), slots `293..332`
  - Bank 6: `0xF4017700`, `40` words (`0x0A0` B), slots `333..372`
  - Bank 7: `0xF4017800`, `32` words (`0x080` B), slots `373..404`
- **32-bit SRAM word packing** (`0xC37DBD80..0xC37DBDA6`, verified against BT.709->601 coefficients and `BlkOfs Cr, Cb` args):
  Each entry stores 3x 7-bit signed deltas in `[-64, +63]`:
  - `bits [22:16]` = **`dY`** (1 step = `1/256`)
  - `bits [14: 8]` = **`dCb`** (1 step = `0.75/256`)
  - `bits [ 6: 0]` = **`dCr`** (1 step = `0.75/256`)
  ```c
  uint32_t word = ((dY & 0x7F) << 16) | ((dCb & 0x7F) << 8) | (dCr & 0x7F);
  ```

## 4. Creative Style Hook (`wrapperCreativeStyle.so`)

- Exported symbol:
  ```cpp
  int WrapperCreativeStyle::setCreativeStyle(
      ViewBaseProduct *view_base,
      WRAPPER_CREATIVE_STYLE style_enum,
      int style_box_idx,
      int contrast,
      int saturation,
      int sharpness);
  // mangled: _ZN20WrapperCreativeStyle16setCreativeStyleEP15ViewBaseProductNS_22WRAPPER_CREATIVE_STYLEEiiii
  ```
- Valid RX100 II menu enum values: **`{1, 2, 7, 8, 9, 12}`** (`0` is invalid and returns `-1`; `1` is Standard/stock; `12` is B&W).
- Custom `.blook` v2 files map to `/mnt/LOOKS/slot_02.blook`, `slot_07.blook`, `slot_08.blook`, `slot_09.blook`, `slot_12.blook`.
