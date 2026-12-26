# Sony DSC-RX100M2 (v1.10) Color Pipeline & Hook Map

Verified by static disassembly of `Update_DSCRX100M2V110.exe` (SHA-256 `0621fe4cce53c80497fbae3647ed6da1b621c9b12d6c423a4100f3271d630e5f`), unpacked via `ma1co/fwtool.py`.

## 1. Platform Summary

- **SoC:** CXD4132 (3x ARM11 MPCore, ARMv6 + Thumb-1, unsigned AES-128 FDAT)
- **Model ID:** `0x32020010`
- **OS:** Linux (kernel `vmlinux.bin`, rootfs `/usr` cramfs on `/dev/nflasha8`, writable VFAT `/setting` on `/dev/nflasha2`) + µITRON RTOS (`av-cam.bin`, ORIL image linked at `VA 0xC3441000`, size `0x627188`)
- **PlayMemories Camera Apps / Android:** None

## 2. Boot-Time Code Execution Hook (Zero NAND Flashing)

Verified in `initrd.img_unpacked/sbin/init` (`set_oreore_env` at `0x9c80`, parser at `0x9978`) and `nflasha8/bin/bootin.elf`:

1. `/sbin/init` mounts `/setting` (`/dev/nflasha2`, writable VFAT) before launching camera processes.
2. `set_oreore_env()` opens `/setting/env.txt`, skips whitespace and `#` comments, parses every `KEY=VALUE` line, and calls `putenv()`.
3. `/sbin/init` launches `/usr/bin/bootin.elf`, which launches `im.elf` inheriting the environment (including `LD_PRELOAD` honored by `/lib/libsonyld.so`).
4. `/setting/kemco.txt` defaults to `warm.mode=2` (WBI hibernation resume from `/dev/nflasha5`). Setting `warm.mode=0` forces a clean cold boot so `env.txt` and `LD_PRELOAD` always run.

**Bootstrap config (on `/setting`):**
```ini
# /setting/env.txt
LD_PRELOAD=/setting/rx100_looks.so
```
*(Put the `.so` on `/setting` rather than the SD card, because `/setting` is mounted before `im.elf` starts while `/mnt` mounts later. The `.so` then reads `.look` files from the SD card `/mnt/LOOKS/`.)*

## 3. Hardware ISP Register Map (`av-cam.bin`, CamCore CC Base `0xF4000000`)

Register offsets match BIONZ X (`CXD90014` / A6000) identically, shifted from `0xF3200000` to `0xF4000000`.

| Block | MMIO Physical Address | Size / Format | Writer VA (`av-cam.bin` off) | First 16 bytes (safety sig) |
| :--- | :--- | :--- | :--- | :--- |
| **Gamma SRAM** | `0xF4015300` | `0x180` B (`96 x u32`, 10-bit knots) + `9 x u32` tail at `0xF4015494` | `0xC3785F94` (`0x344F94`) | `10b50168ff22044607488132cef650f8` |
| **Gamma Control** | `0xF4015480` | `+0x00, +0x04, +0x08, +0x38` | `0xC3785F80` (`0x344F80`) | `0d4902880a6042884a6082888a60c088` |
| **3x3 Color Matrix (Main/Still)** | `0xF401550C` | 3 ctrl regs at `0xF4015500..+08`, then `9 x s16` Q10 written as `u32` at `+0x0C..+0x2C` | `0xC35795F4` (`0x1385F4`) | `114902780a6042784a6082788a600422` |
| **3x3 Color Matrix (Live View)** | `0xF401C308..+1C` | Packed 13-bit signed 3x3 matrix | `0xC3578388` (`0x137388`) | `9f4910b48b6804889e4ae4041340e408` |
| **3D LUT Write Enable** | `0xF4015D40` | Write `1` before bank writes, `0` after | `0xC34A2DF8` (`0x061DF8`) | `70b504462a4d01202860ff2229486168` |
| **3D LUT SRAM (8 Banks)** | `0xF4017000..7800` | `0x654` B (`405 x u32`) across 8 banks | `0xC34A2DF8` (`0x061DF8`) | *(same function as above)* |

### 3D LUT Hardware Encoding (`Create3DLUT` at `0xC37DBB2C`)

- **Lattice dimensions:** `5 (Y) x 9 (Cb) x 9 (Cr) = 405` points (`0x654` = `1620` bytes total).
- **Scatter table:** `VA 0xC3A01C6A` (`av-cam.bin` offset `0x5C0C6A`, `405 x u16`, extracted to `rx100m2_lut_scatter.json`). Verified bijection onto `0..404`:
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
- **32-bit SRAM word packing** (`0xC37DBD80..0xC37DBDA6`):
  Each entry stores 3x 7-bit signed deltas `(dY, dCr, dCb)` in `[-64, +63]`:
  ```c
  uint32_t word = ((dY & 0x7F) << 16) | ((dCr & 0x7F) << 8) | (dCb & 0x7F);
  ```

### Runtime Patch Strategy (RAM-Only, Reversible on Power-Off)

1. Confirm `av-cam.bin` physical load address via `serviceshell` (`/proc/iomem`, expected `PA 0x83441000` where `VA = PA + 0x40000000`, inside `memrsv=0xFF4000@0x82D90000` in `kemco.txt`).
2. Verify the 16-byte safety signature of each writer function in DDR via `/dev/mem` before touching anything.
3. Patch the first 2 bytes of each active writer to Thumb `bx lr` (`0x70 0x47`), flush cache / wait for ISP settle, and write the custom Gamma + 3x3 Matrix + 8-bank 3D LUT directly to `0xF401xxxx`.
4. To restore stock: write back the saved 2-byte prologues and trigger a Creative Style change (or power off).

## 4. UI & Quick-Switch Hook Points (`im.elf` / `LD_PRELOAD`)

All of these C++ symbols are **unstripped dynamic exports** in `/usr/lib/`, so `rx100_looks.so` can interpose them directly via `dlsym(RTLD_NEXT, ...)`:

- **Creative Style hook (`wrapperCreativeStyle.so`, accessible from `Fn` & Control Ring):**
  - `_ZN20WrapperCreativeStyle16setCreativeStyleEP15ViewBaseProductNS_22WRAPPER_CREATIVE_STYLEEiiii`
  - `_ZN20WrapperCreativeStyle16getCreativeStyleEP15ViewBaseProductPNS_22WRAPPER_CREATIVE_STYLEEPiS4_S4_S4_S2_i`
- **Hardware key/button hook (`libObj.so`):**
  - `_ZNK2ux6wgtsys8KeyEvent6getKeyEv`
  - `_ZNK2ux6wgtsys8KeyEvent12getEventTypeEv`
- **On-screen label / HUD text override (`libObj.so`):**
  - `_ZN2ux6gfxeng10TextSprite9setStringEPKc`
  - `_ZN2ux6gfxeng10TextSprite9setStringEj`
- **Direct OSD pixel draw (`libmpr.so`):**
  - `_ZN5MprIf10DrawPixelsEmN3MPR9ColorModeEm`
- **Persistent settings read/write (`libbackup.so` / `libObj.so`):**
  - `Backup_read`, `Backup_write`, `Backup_read_4Byte`
