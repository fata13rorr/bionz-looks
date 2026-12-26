# Persistence across power cycles (design only)

**Status: nothing here is implemented, and nothing may be written to `/setting` yet.** `/setting` is NAND.
A mistake survives a battery pull and can stop the camera from booting.

## Why a kill switch inside `bionz_looks.so` is not enough

`/sbin/init` puts `LD_PRELOAD` from `/setting/env.txt` into the environment of everything it starts. If
the library cannot be loaded (missing file, bad ELF, `/setting` not mounted), `libsonyld.so` aborts the
process **before any of our code runs**: `bootin.elf`, the shell and `im.elf` all die. With
`exception.reboot=1` that can become a boot loop. A check in our constructor or hook never executes.
The decision to load must therefore be made, and the "arm" state consumed, **before** `LD_PRELOAD` is set.

## Design

A small **static** launcher (no dynamic loader, same build as `rx100_isp_test`) runs before the UI and is
the only thing that ever sets `LD_PRELOAD`. `env.txt` never contains it.

| Step | Launcher action | Protects against |
|---|---|---|
| 1 | No `/setting/looks/arm` -> exec stock boot | default state is stock |
| 2 | **Delete `arm`, fsync, re-check it is gone**; if that fails -> stock | any crash later: the next boot is stock |
| 3 | `boot_count >= 2` without a "healthy" mark -> stock; else increment and fsync | hangs that never crash |
| 4 | `LOOKS/DISABLE` on the SD card -> stock. Card not mounted in time -> **stock** | user-operated kill switch, no USB needed |
| 5 | Check size + CRC of the `.so`, and test-load it in a child process with a timeout | corrupt or unloadable library |
| 6 | exec boot with `LD_PRELOAD` set | |
| 7 | After 60 s of working UI, the library resets `boot_count` and re-creates `arm` | re-arm only after proven success |

`arm` is one-shot by construction: a boot that does not reach step 7 is always followed by a stock boot.

## Open question that blocks this

**What runs the launcher?** Known options: `init=` in `/setting/kemco.txt`, or a `dmode` other than `3`
in `/setting/mode/dmode`. Both are themselves NAND edits read before our code, so a mistake in *that*
file has no software fallback. Neither has been tested. Starting looks by hand over USB each session
avoids the problem entirely and may be good enough.

## Conditions before writing any code

1. RAM-only looks work on hardware (`run-detached`, all four test presets, H10 paths understood).
2. **USB recovery is proven on this camera**: with the UI deliberately prevented from starting (from
   RAM), the USB updater shell must still connect and be able to edit `/setting`. If it needs a working
   `im.elf`, persistence is off the table.
3. Byte-exact backups of `/setting` and all NAND partitions are stored off the camera and a restore
   has been rehearsed.
4. Behaviour of `warm.mode=2` is understood: a warm resume may skip `init` and so skip the launcher,
   or restore RAM that still holds patched writers.
5. The launcher passes fault-injection tests off-camera: power cut between every pair of steps.
