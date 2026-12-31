# Sony DSC-RX100 (M1), firmware v1.00 and v1.10 — Verified Live Map

The upstream target is the RX100 II (`DSC-RX100M2`, v1.10). This document records the
separate, hardware-verified profiles for the **original RX100 (`DSC-RX100`)**:
firmware **v1.00** (`rx100m1`) and **v1.10** (`rx100m1_v110`).

> **Live status:** HUD, short-tap Quick Shift, long-hold Film Picker, wheel/5-way
> navigation, OK confirm, and look application were exercised on the original
> RX100 under both firmware versions. Normal idle power-off preserves the HUD
> (RAM/warm boot); pull the battery for a full reset. The stock gamma/color-matrix
> path is active in `P`/`A`/`S`/`M` mode with **Creative Style → Standard** (the
> same prerequisites as the M2 target).

## Target identity and memory layout

| Item | RX100 M1 v1.00 / v1.10 value |
| :--- | :--- |
| USB (Mass Storage) | `054c:0529`, product string `DSC-RX100` |
| Firmware | `1.00` (`rx100m1`) or `1.10` (`rx100m1_v110`) |
| `av-cam` physical base | `0x83431000` |
| `av-cam` virtual base | `0xC3431000` (PA + `0x40000000`) |
| `ORIL` magic | at `av-cam + 0x04` (`0x4C49524F`) |
| `kemco.txt` reserved region | `0x82D90000 .. 0x83D10000` (`memrsv=0xF80000`) |
| Live captured image | 6.25 MB read-back at `0x83431000` |

The live read-back SHA-256 is
`270ede5865e49296db21db8ce7d24358398c9ab9ef73bce7da4fc1fa75ff5c87`
(PA range `0x83431000 .. 0x83A71000`). The image begins with the same ARM stub and
`ORIL` header as the M2 build, but the code/data offsets below are M1-specific.
The official v1.10 `av-cam.bin` is 6,186,492 bytes
(SHA-256 `0ad0f15eb1b7c97acf4ca4dfd06708c587f447013dda9509ec125f1adcc34aec`);
its load base, `ORIL` location, 0x640000 window and `memrsv` values are the same.

## Verified CXD4132 writer offsets

All offsets are from the `av-cam` virtual base `0xC3431000`. They were found in
the live v1.00 dump and v1.10 firmware, and both `probe-ddr` profiles passed on
the live camera.

| Writer | v1.00 offset | v1.10 offset | Destination |
| :--- | ---: | ---: | :--- |
| Gamma SRAM | `0x0035FD80` | `0x0035FD60` | `0xF4015300` (96 words), ctrl `0xF4015480` |
| Main still matrix | `0x00277D3C` | `0x00277D1C` | `0xF4015500`, matrix at `+0x0C` |
| Live-view matrix | `0x00276AD4` | `0x00276AB4` | `0xF401C300`, packed matrix at `+0x08` |
| 3D LUT control | `0x000C1314` | `0x000C1314` | `0xF4015D00` control words |
| 3D LUT change entry | `0x000C1380` | `0x000C1380` | sets WEN `0xF4015D40`, uses 8-bank table |

Add `0xC3431000` to an offset to get the virtual address (for example main is
`0xC36A8D3C` on v1.00 and `0xC36A8D1C` on v1.10).

The exact 32-byte guards used by the engine are in
[`include/cxd4132_isp.h`](../include/cxd4132_isp.h) under `RX100_TARGET_M1`.
Compared with M1 v1.10, gamma/main/LV shifted by `+0x20`; the LUT helper addresses
in v1.00 and v1.10 match. Only the gamma guard differs by content between the two
versions (bytes 14–15 of the 32-byte guard: `f0 fc` in v1.00, `00 fd` in v1.10);
the other three guards are byte-identical. Do **not** use v1.10 offsets for a
v1.00 camera (or vice versa).

The MMIO base addresses are unchanged from the M2 map:

- Gamma: `0xF4015300` (96 × u32), ctrl `0xF4015480`, segment log2 counts `0xF4015494`
- Main matrix: `0xF401550C`; live-view raw matrix: `0xF401C308`
- 3D LUT ctrl/WEN: `0xF4015D00` / `0xF4015D40`; banks `0xF4017000..0xF4017800`

The live `probe-mmio` snapshot reported gamma segment counts
`(2, 2, 4, 3, 4, 4, 3, 4, 3)`, exactly matching the 9-segment gamma geometry used
by the bundled `.blook` presets. The stock snapshot was accepted and written to
`/tmp/rx100_stock_isp.bin`. As on M2, the still/live-view matrices can read identity
while the camera is in USB service mode or in modes such as iAuto — use
`P`/`A`/`S`/`M` with Creative Style **Standard** for real live-view/still color.

## Userspace addresses

| Item | Live M1 value |
| :--- | :--- |
| `im.elf` | PID 387 during the test; base `0x8000` (same `im.elf` hash as M1 v1.10) |
| `libObj.so` load base | `0x40044000` |
| `InfraInput` instance global | `0x00F7EC30` (v1.00) / `0x00F7D65C` (v1.10) from `libObj.so` base |
| OSD plane 0 | `/dev/stream` PA `0x866F0000`, 0x96000 bytes |
| OSD plane 1 | `/dev/stream` PA `0x86786000`, 0x96000 bytes |
| `/tmp` | `/dev/nflasha7` VFAT, rw,sync,dirsync (survives warm power off) |

The `InfraInput` offsets were derived from each firmware's exported
`InfraInput::GetInstance()` method. v1.00 adds its literal at `0x815B8A` to PC
`0x7690A6`; v1.10 loads `0x8156AE` from `0x768014` and adds PC `0x767FAE`
(`0xF7D65C`). The rest of the `InfraInput` layout is the same on both; only the
singleton global offset and the surrounding `libObj.so` binary differ.

The OSD discovery in `src/rx100_isp_test.c` scans `/proc/<pid>/maps`; on this
camera `im.elf` is PID 387, `libObj.so` is at `0x40044000`, and the two 0x96000
`/dev/stream` mappings resolve to the same PAs as M2. The input scanner finds
`InfraInput` from the running `libObj.so` and permits the menu only after the
normal model checks.

## M1 service-mode quirks (important for deployment)

The M1 firmware accepts the Sony senser authentication and normal service
operations (memory reads, file reads/writes), but:

1. **ProductInfo commands return status 128.** PMCA's `readHasp()` and
   `setTerminalEnable()` both use ProductInfo; neither works on M1.
   `PmcaSenserAdapter` is therefore constructed with `check_hasp=False` for both
   M1 targets.
2. **The terminal still works through AdjustControl only.** Sending
   `_sendAdjustControlPacket(0x601, 0x1F, b"\x02")` opens the BusyBox shell
   and `b"\x00"` closes it. `m1_terminal=True` makes `runShellCommand()` use that
   path. This was verified by a live shell (`uname`, `/proc` maps, upload/run)
   on both firmware versions.
3. **M1 idle button sentinel is `0xFFFFFFFF` on both versions.** Directional/wheel `state_arr`
   entries are all `0xFFFFFFFF` when released (tactile keys such as Delete are
   `0`). M2 used `0x7FFFFFFF`. Normalize **only the exact sentinels**
   `0x7FFFFFFF` / `0xFFFFFFFF`: the rear wheel reports `+24 (0x18)` for down
   and `-24 (0xFFFFFFE8)` for up. `rx100_input_status()` and the rotary
   consumer must let that signed status through; `consume_dial`'s existing
   `(int32_t)m < 0` check then decodes up as direction `-1`. Widening the idle
   test to `>= 0x7FFFFFFC` hides up-scroll; not treating `0xFFFFFFFF` as idle
   makes all direction bits look held, so the picker auto-repeats and OK is
   masked.
4. **`InfraInput` layout matches M2** (`state_arr` stride 0x24, status at +0x08,
   inhibit at +0x20; descriptor stride 0x30, key code at +0x08), but its singleton
   global has the M1 offset above.
5. **Idle service-mode sessions time out.** After about a minute without an
   authenticated transaction the camera leaves PID `0x0336` and appears as
   `054c:05be` (HID). That mode is not usable for PMCA; power-cycle the camera to
   return to `054c:0529`. The normal `PmcaSenserAdapter` session keeps the link
   alive while it is doing work.

`probe-ddr` output uses the selected target's 32-byte guards. `probe-mmio`,
`apply`, `restore`, `hud`, and `stop` work through the normal PMCA service shell
path once `m1_terminal=True` is set.

## v1.10 warm-wake gamma layout

On v1.10, a normal idle power-off preserves the HUD (`warm.mode=2`) as on v1.00, but
the camera rearranges the nine gamma knot registers at `0xF4015494` on wake:

| State | `0xF4015494[0..8]` |
| :--- | :--- |
| v1.00/v1.10 after apply / after fresh deploy | `2,2,4,3,4,4,3,4,3` |
| v1.10 after normal idle power-off → power-on | `4,4,4,4,3,3,2,3,2` |

Both layouts sum to 96 gamma knots, but the preset's 96 gamma words were built for
`2,2,4,3,4,4,3,4,3`. The firmware gamma writer at `0x35FD60` (v1.10) writes both
the 96 gamma words and the nine knot counts; our apply path therefore writes
`blk->gamma_seg_counts` to `0xF4015494` together with the gamma table (the slow
path verifies readback; `isp_restore_stock` restores the snapshot's counts the
same way). The MMIO mapping for `0xF4015494` must be **writable** during
apply/restore. It was originally mapped read-only; writing it faulted the HUD
immediately after arming, making the menu appear gone. Use `rx100m1_v110` for
v1.10; with the writable map and count-write, look changes work after wake.

Also specific to the v1.10 M1 target: its live Standard matrix is diagonal
(all off-diagonals zero), unlike the v1.00 stock matrix. The normal identity guard
therefore refuses to apply on v1.10. `rx100m1_v110` accepts that stable diagonal
matrix as the stock baseline. On v1.10 the stock matrix is accepted from a
settled live snapshot, not from the M2 constants.

## Build and deploy

```bash
cd bionz-looks
make TARGET=rx100m1       # M1 v1.00 -> build-rx100m1/
make TARGET=rx100m1_v110  # M1 v1.10 -> build-rx100m1_v110/
make test

# Linux/macOS host with PMCA-RE installed
sudo ../.pmca-venv/bin/python tools/deploy_hud.py \
  --target rx100m1 --pmca-dir ../Sony-PMCA-RE
sudo ../.pmca-venv/bin/python tools/deploy_hud.py \
  --target rx100m1_v110 --pmca-dir ../Sony-PMCA-RE
```

This writes only to `/tmp` and live RAM. Pull the battery for ~10 seconds to
return to stock; `/setting/kemco.txt` sets `warm.mode=2`.

### macOS 15.3+ USB-access note

PMCA's macOS-native Sony driver can identify the camera (`pmca-console.py info -d
native`) but only implements Sony mass-storage SCSI commands, not the senser
sequence. Service mode needs libusb. On the macOS 15.8 host used to validate this
profile, libusb 1.0.30 could open the device but failed to claim the
`IOUSBHostInterface` with `IOCreatePlugInInterfaceForService: out of resources`
(also as root). The working route was a Linux VM with the camera passed through:
VMware Fusion auto-connect rules for `0x054c:0x0529` (Mass Storage),
`0x054c:0x0336` (service mode), `0x054c:0x02a9` (alternate senser PID), and
`0x054c:0x05be` (HID timeout state). Run the same `deploy_hud.py` command inside
the Linux guest. On older macOS versions the native libusb route may work
directly; the M1 code itself does not depend on the VM.

### Known limits / not yet verified on M1

- `--install-persist` is intentionally refused for both `--target rx100m1` and
  `--target rx100m1_v110`; the boot wrapper/persistence path was not
  hardware-verified on the original RX100.
- `watch` mode depends on the M2 Creative Style backup ID and was not tested on
  M1.
- The bundled 21 presets use gamma + main matrix + live-view matrix only
  (`BLOOK_HAS_LUT3D` is not set). The M1 3D-LUT change entry is guarded and
  signature-checked, but custom `.cube` 3D-LUT paths are not hardware-verified
  on M1; treat 3D-LUT looks as experimental there.
- `tools/fetch_firmware.py` still fetches the M2 v1.10 package. It is not needed
  for the M1 profiles; the v1.00 offsets come from the live camera dump and the
  v1.10 offsets from the official Sony `Update_DSCRX100V110.exe`.

## Raw probe helper

`tools/probe_m1.py` is the first-contact read-only probe used to derive the v1.00 map:
it enters PMCA service mode, reads the M1 av-cam memory, and saves the header,
6.25 MB dump, `/usr/bin/im.elf`, `/usr/lib/libObj.so`, `/usr/bin/bk.elf`, and
`/setting/kemco.txt`. Run it from a Linux host (or a Linux VM with the camera
passed through) with the PMCA venv:

```bash
sudo .pmca-venv/bin/python bionz-looks/tools/probe_m1.py \
  --pmca-dir Sony-PMCA-RE --out-dir dumps/rx100_m1_probe
```
