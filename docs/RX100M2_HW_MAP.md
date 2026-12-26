# Sony DSC-RX100M2 (v1.10) Color Pipeline & Hook Map

Verified by static disassembly of `Update_DSCRX100M2V110.exe` (SHA-256 `0621fe4cce53c80497fbae3647ed6da1b621c9b12d6c423a4100f3271d630e5f`), unpacked via `ma1co/fwtool.py`.

> **Live hardware verification status (DSC-RX100M2 v1.10):**
> - **Verified on physical hardware:**
>   - `av-cam.bin` loads at `PA 0x83441000` (`ORIL` header + all four 32-byte writer signatures confirmed on both v1.00 and v1.10).
>   - USB Service Mode (`senser`) + `readHasp()` + `readMemory()` + live BusyBox v1.13.4 root shell + `/dev/mem` mmap work.
>   - `/tmp` is mounted on **NAND VFAT `/dev/nflasha7`** (`rw,sync,dirsync` — NOT tmpfs!).
>   - Detached background execution (`run-detached`) survives USB unplug into Gallery, Live View, and still capture.
>   - **Direct MMIO look injection works end-to-end on BOTH Live View LCD and saved 20MP JPEGs!** (`test_both_mat_swaprb.blook`: `stock snapshot: rc=0`, `apply: rc=0`, full word readback OK, 60s hold, `auto-restore: rc=0`, `exit code 0`).
>   - Live ISP stock snapshot revealed real hardware gamma segment counts **`(2, 2, 4, 3, 4, 4, 3, 4, 3)`** at `0xF4015494`, diffuse white (`1023`) around input `~1024/2048` (+1 stop highlight headroom), live 16-bit Main Matrix (`0xF401550C`) & live 13-bit LV Matrix (`0xF401C308`) both populated (`[1252, -257, 29; -98, 1227, -105; 37, -256, 1244]`), and H10 source tables in live RAM (`T = 0xC3AA2448`, LUT source `0xC3AA2D48`).
> - **v1.00 vs v1.10 diff (from live v1.00 dump vs official v1.10 `av-cam.bin`):** `0x000000..0x4264BC` (first 4.35 MB, covering the entire CamCore ISP/gamma/matrix/LUT code) has **zero code differences**; v1.10 changes are surgical lens/AF routines around `0x47B680`, `0x4A4560`, and `0x4BACD0`.

## 1. Platform Summary

- **SoC:** CXD4132 (3x ARM11 MPCore, ARMv6 SoftVFP, unsigned AES-128 FDAT)
- **Model ID:** `0x32020010`
- **OS:** Linux `2.6.29.6-rt24-alp_nl` (`vmlinux.bin`, rootfs `/usr` cramfs on `/dev/nflasha8`, writable NAND VFAT `/setting` on `/dev/nflasha2`) + µITRON RTOS (`av-cam.bin`, ORIL image linked at `VA 0xC3441000`, size `0x627188`)
- **PlayMemories Camera Apps / Android:** None
- **Reset:** `/setting/kemco.txt` sets `warm.mode=2`, so switching the camera off may be a warm suspend that keeps RAM (and any patched writer) alive. **Pull the battery** (USB unplugged, wait about 10 s) for a guaranteed RAM reset. Never rely on the power switch.

### Probing order

| Command | Touches | Failure means |
| :--- | :--- | :--- |
| `probe-ddr` | av-cam DDR only (`ORIL` + 4 x 32-byte signatures). Never maps `0xF4xxxxxx`. | wrong load address or firmware: stop |
| `probe-mmio` | runs `probe-ddr` first, then reads ISP registers | killed after "dying here = ISP clock-gated": the ISP has no clock in this mode (expected risk in USB mode). Not saved: idle/implausible values |

`probe-mmio` saves `/tmp/rx100_stock_isp.bin` only if all writers are stock, two consecutive reads match and the values are plausible.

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
| **Gamma Segment Counts** | `0xF4015494` | `9 x u32` log2 knot counts | `0xC3785F94` (`0x344F94`) | Live stock `(2,2,4,3,4,4,3,4,3)`, starts `(0,8,16,32,64,128,256,512,1024)` |
| **3x3 Color Matrix (Main/Still)** | `0xF401550C` | 3 ctrl regs at `+0x00..+08`, `9 x s16` Q10 as `u32` at `+0x0C..+2C` | `0xC35795F4` (`0x1385F4`) | May hold sensor/WB matrix; compose `look x stock` |
| **3x3 Color Matrix (Live View)** | `0xF401C308..+1C` | Packed 13-bit signed 3x3 matrix | `0xC3578388` (`0x137388`) | 2 regs per row: `(c0<<16)\|c1`, `(c2<<16)` |
| **3D LUT Status / Write Enable** | `0xF4015D00..28` / `0xF4015D40` | Write `1` to `0xF4015D40` before bank writes, `0` after | `0xC34A2DF8` (`0x061DF8`) | Always clear WEN=0 on exit |
| **3D LUT SRAM (8 Banks)** | `0xF4017000..7800` | `0x654` B (`405 x u32`) across 8 banks | `0xC34A2DF8` (`0x061DF8`) | Called via `0xC34E85B8` (`CamCore Change 3D-Lut`) |

### Alternate Firmware Write Paths (Known Bypass Risk — H10)

The four primary writers above do not cover every hardware path:
- **Mode 9:** gamma goes to `0xF401C700`/`0xF401C800` (`0xC35785C8`), only the Live View matrix is written, and no 3D LUT is written at all. The Live View matrix has no other writer, so it may be idle elsewhere.
- **Staged (`context[5] == 1`):** matrix, gamma and LUT go into a register image in DDR that is loaded later.

Both matrices are fed from the same nine values. Full trace, source-table addresses and RAM-dump parser: [`H10_SOURCE_DESIGN.md`](H10_SOURCE_DESIGN.md).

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
  `tests/test_unicorn_isp.py` runs the real `Create3DLUT` and confirms the bit positions, the scatter table, and (from its BT.709->601 coefficients) which field and axis is Cb and which is Cr.
- **The chroma axis is companded, not linear.** The firmware's own colour conversion expands node codes and `dCb`/`dCr` through a table at `0xC3A01B68` (`0..128 -> 0..512`) before doing linear maths, and compresses the result with `0xC3A01967`. The 9 chroma nodes therefore sit at these fractions of full-scale chroma (0.5):

  | Node offset from centre | 0 | +-1 | +-2 | +-3 | +-4 |
  | :--- | :--- | :--- | :--- | :--- | :--- |
  | Linear assumption | 0 | 0.25 | 0.50 | 0.75 | 1.00 |
  | Firmware table | 0 | 0.107 | 0.279 | 0.557 | 1.000 |

  A 3D LUT compiled with evenly spaced chroma nodes and linear deltas will be wrong for moderately saturated colours. Inferred from firmware maths; confirm on hardware with a saturation ramp. The Y axis is linear (`0, 64, 128, 192, 256`).

## 4. Creative Style Backup ID & Hook (`bk.elf` / `wrapperCreativeStyle.so`)

- **Live Backup ID (verified on hardware):** `0x01070175` (`COLOR_MODE_TYPE`), readable via `/usr/bin/bk.elf r 0x01070175`.
  - Raw byte -> Creative Style mapping (`wrapperCreativeStyle.so`): `0` = Standard (`slot 1`), `1` = Vivid (`slot 2`), `10` = Portrait (`slot 7`), `11` = Landscape (`slot 8`), `12` = Sunset (`slot 9`), `5` = B&W (`slot 12`).
  - Note: Sony's built-in `Sunset` style injects a heavy upstream orange WB shift before CamCore CC; running custom looks from `Standard` via the Custom On-Screen HUD avoids that cast completely.
- Exported symbol (`wrapperCreativeStyle.so`):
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
- Valid RX100 II built-in Creative Style menu slots: **`{1, 2, 7, 8, 9, 12}`** (`1` = Standard/stock; `12` = B&W). All 12 presets (`slot_02.blook`..`slot_13.blook`) are selectable directly from the Custom On-Screen HUD & Film Picker Menu (`rx100_isp_test hud`).

## 5. On-Screen Display (OSD) & Hardware Button Map (Verified Live on RX100M2 v1.10)

The RX100 II does not expose `/dev/fb0` or `/dev/input/event*` kernel drivers; both live inside `im.elf` (typically `PID ~429`).

### Double-Buffered OSD Framebuffers (`/dev/stream`)
- Discovered dynamically from `/proc/<im_pid>/maps` (two `0x96000`-byte `/dev/stream` mappings):
  - **Plane 0 PA:** `0x866F0000` (`640 x 480`, 16-bpp `RGBA4444`, `614,400` bytes)
  - **Plane 1 PA:** `0x86786000` (`640 x 480`, 16-bpp `RGBA4444`, `614,400` bytes)
- **Pixel format:** `R[15:12] | G[11:8] | B[7:4] | A[3:0]` (`0x0000` = fully transparent, shows Live View underneath).
- **Zero-flicker rendering:** `src/osd_hud.h` renders into off-screen shadow buffers (`g_menu_buf`, `g_pill_buf`), blits via 32-bit word stores to both planes, and runs a 60 Hz 8×8-grid band-healing sync (`osd_sync_rect_bands`) to overwrite any blinking Sony Live View icon inside the menu/pill rectangle without flicker.

### Hardware Buttons (`InfraInput` Singleton in `libObj.so`)
- **Singleton pointer:** `libObj.so_base + 0x00FBB9A0` -> `InfraInput*`
  - `+0x18`: `desc_arr` (`0x30`-byte entries, `key_code` at `+0x08`)
  - `+0x1C`: `num_keys` (`485`)
  - `+0x24`: `state_arr` (`0x24`-byte entries, live `status` at `+0x08`, per-key `inhibit` byte at `+0x20`)
  - `+0x44`: `uint8_t ilog_play` — **must stay `0`** (`InfraInput::RecvThread @ 0x16d6ee` drops all physical button packets *before* updating `state_arr` when non-zero!).
- **Per-key UI suppression (`InfraInput::EventThread @ 0x16cc52 -> 0x16cd64`):** `EventThread` unconditionally writes `state_arr[i].status` *first*, then checks `state_arr[i].inhibit` (`+0x20`) and suppresses Sony's UI callbacks when non-zero.
- **ARM11 MPCore VIPT cache coherence:** `im.elf` runs on a 3-core ARM11 MPCore with a 32 KB 4-way VIPT L1 cache (`8 KB`/way = 2 page colors, `va & 0x3000`). To guarantee writes to `state_arr[i].inhibit` are immediately visible to `im.elf`, `src/rx100_input.h` reserves a 32 KB VA window and maps each `/dev/mem` page with `MAP_FIXED` at the exact same `(our_va & 0x3000) == (im_va & 0x3000)` color.
- **Verified physical key codes:**
  - `0x000001F8` `KEY_TACT_DELETE` (`?` / Trash button)
  - `0x000070C3` `KEY_TACT_5WAY_ALL` (5-way D-Pad + Center bitmask: `UP=0x0101`, `DOWN=0x0202`, `RIGHT=0x0404`, `LEFT=0x0808`, `CENTER=0x1010`)
  - `0x00007095` `KEY_TACT_FN` (`Fn`), `0x000001AB` `KEY_TACT_MENU` (`MENU`), `0x000001F7` `KEY_TACT_PLAY` (`Play`), `0x000001F1` `KEY_RELEASE_LOCK` (`S1` half-shutter), `0x000000A7` `KEY_RELEASE_CAP` (`S2` shutter)
  - Individual fallbacks & rear wheel: `0x0003` (`UP`), `0x0030` (`DOWN`), `0x0015` (`LEFT`), `0x01AF` (`RIGHT`), `0x01AC` (`ENTER`), `0x01F9` (`DISP`), `0x10000016` (`KEY_OTHER_WHEEL`)
