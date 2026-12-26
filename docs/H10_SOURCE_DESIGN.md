# H10: covering every colour path (source-level design)

**Problem.** `rx100_isp_test` blocks four writer functions and fills the ISP SRAM directly. That only
works on paths that go through those writers. This note maps the paths that do not, and says what to
patch instead. Everything here is static analysis of `av-cam.bin` v1.10 unless marked **[assumed]**.

## 1. What to expect on hardware, by path

`C` is the per-call context (built on the task stack by `0xC34E78F6`, never worth searching for).

| Path | Selector | Gamma | Matrix | 3D LUT | Do our 4 patches cover it? |
|---|---|---|---|---|---|
| **Direct** `0xC34E88B6`, `0xC34E8900`, `0xC34E8960` | `C[5] == 0` | `0xF4015300` | main `0xF401550C` | 8 banks | **Yes** |
| **Mode 9** `0xC34E8778`, `0xC34E89A4` | `C[0x81] == 9` (gamma: `G[0xC71] == 9`) | `0xF401C700` + `0xF401C800` | **LV `0xF401C308` only** | **not written** | **LV matrix only** |
| **Staged** `0xC34E8A28` | `C[5] == 1` | register image in DDR | register image in DDR | staging buffer in DDR | **No** |

Consequences for bring-up:

- The "Live View" matrix at `0xF401C308` has one writer, reached only on the mode-9 path. It may be
  idle in P/A/S/M Live View, so `test_03` showing nothing there is *not* a failure. Which shooting
  modes are "mode 9" is unknown (movie is the obvious guess, **[assumed]**).
- In mode 9, `test_01`, `test_02` and `test_04` should show nothing.
- If Live View changes but the saved JPEG does not, suspect the staged path.

### The staged path
`0xC36F1378` is the only one of the 18 callers of `0xC34E78F6` that sets `C[5] = 1`. It is called once,
from `0xC35EA942`. The same function first calls `0xC37877C8(buffer, reg_base)`, which computes, for
each register block, "where this register lives inside `buffer`" and stores it in globals:

| Global | Shadow of |
|---|---|
| `*0xC3C77158` | `0xF4015500` (main matrix; used by `0xC357A524`) |
| `*0xC3C7BCF0`, `+4`, `+8` | gamma `0xF4015300`, segment counts `0xF4015494`, `0xF4015400` |

So it builds a complete ISP register image in DDR. Something else loads it later (DMA, **[assumed]**),
overwriting anything we put in SRAM. The LUT goes through `0xC34E8626`, a `0x654`-byte copy to the
buffer passed as `r1`.

## 2. Where the values come from

`P = *(C + 0x17C)` holds the final parameters. **Every matrix path reads the same nine values.**

| Field | Type | Consumer |
|---|---|---|
| `P+0x0E` | 9 x s16 Q10 | main (`0xC34E86A0`), staged (`0xC357A524`) *and* LV (`0xC34E86E8`) |
| `P+0x90` | u32 pointer | the 405-word LUT, already scattered and packed |
| `P+0x94` | u16 | LUT valid flag; must be `1`, otherwise no LUT is written |

`P` is `R + 0x174`, where `R` is the first argument of the entry points. Most callers pass
`R = X + 0x1E90`, so `P = X + 0x2004` in a dynamically allocated `X`.

Upstream, in order:

1. **Matrix table** — `0xC36F23AA(out, idx, obj)`: `T = **obj`, then
   `idx <= 7: T + 0x48 + 18*idx`; `8 <= idx <= 14: T + 0x370 + 18*idx` (i.e. `T+0x400..`); `idx >= 15`: no-op.
   Index 7 is then blended with `T+0xB4` (index 6) using a weight from `C[0x27]`.
   `T` is `0xC3AA2448`, or `0xC3AA4148` when `*(u8*)0xC3C66D5F == 1`.
2. **Matrix post-processing** — `0xC37DDD28`, then `0xC36F6734`/`0xC36F6750` -> `P+0x0E`.
   For state `*(obj[2]+0xA)` in `{4,5,6}`, `P` is instead copied whole (`0xA4` bytes) from `0xC3BCBDA4`.
3. **LUT source** — `0xC37DC208` selects a table of 3 planes x 405 signed bytes (`dY, dCb, dCr`,
   index `y*81 + cb*9 + cr`): `0xC3AA2D48`, `0xC3AA3248`, `0xC3AA3748`. A 2-plane variant (`dCb, dCr`,
   no Y dependence) is at `0xC3AA3C48 + 0xA2*n`, `n < 3`.
4. **LUT build** — `Create3DLUT` (`0xC37DBB2C`) packs/scatters into `W + 0x8A0 + 0x654*C[4]`, with
   **static** `W = 0xC3AB4898`: buffers `0xC3AB5138` and `0xC3AB578C`. `P+0x90` points at one of them.
5. **Gamma** — `G+0x000` 96 x u32, `G+0x180` 9 x u32 segment counts, mode byte `G+0xC71`. Default curve:
   96 x u16 at `0xC3AA5BD0`, segment table u16 at `+0xC0`, read in pair-swapped order
   `1,0,3,2,5,4,7,6,8` (`0xC3654606`).

### Mode-9 gamma format (`0xC35785C8`)
Argument is `{u16 *a, u16 *b}`: `a` = `0xC0` bytes to `0xF401C700`, `b` = `0xA0` bytes to `0xF401C800`.
Both arrays are built by `0xC36545D0`, which swaps each pair, so as 32-bit words
`reg[k] = (src[2k] << 16) | src[2k+1]`. `a` comes from the same 96 values as `G+0`; `b` comes from the
constant 80-entry ramp at `0xC397FAAC` (16, 32, 48, ...) and must not be changed.

## 3. Recommended design

Patch **data at the source**, not more writers. The tuning tables and `W` buffers are plain DDR: no
code patch, no I-cache flush, no MMIO, so no clock-gating risk.

| Block | Patch point | Covers | Caveat |
|---|---|---|---|
| Matrix | all 15 matrices in the active `T`: `new = look x stock` | direct, mode 9, staged | 13-bit clamp; post-processing follows, so B&W looks may be altered by it; states 4-6 use `0xC3BCBDA4` |
| 3D LUT | the 3-plane source tables | direct, staged | per-style strength scaling (`0xC37DB5B8`) still applies |
| Gamma | `0xC3AA5BD0` first, to learn whether live gamma follows it | direct, mode 9 | the usual curve is computed by `0xC365468C`; if the table is ignored, fall back to the writers below |

Fallback for gamma, and for mode 9 in general: also patch `0xC35785C8` to `bx lr` and write 48 words to
`0xF401C700` in the format above. `0xC34E8778` never writes a 3D LUT, so in mode 9 a look can only be
gamma + matrix.

Order of work, each step gated on the previous one:

1. Capture dumps (below) in P Live View, movie Live View, and right after a JPEG. Compare them.
2. Matrix-only source patch, R<->B swap, on one `T`. Check Live View, movie, JPEG.
3. LUT source tables. 4. Gamma.

Tables are loaded at boot, so every patch needs a full stock copy taken first and a signature: accept
`T` only if all 15 matrices have a positive diagonal and rows summing to about 1024.

## 4. Reading the structures from the RAM dump

The dump is `PA 0x83441000..0x83D84000` (9,711,616 bytes). `file offset = VA - 0xC3441000`. The
addresses above `0xC3A68188` lie past the end of `av-cam.bin`, so they are only visible in a live dump.
Task stacks and the object `X` may lie outside this range; `P` is found through its LUT pointer.

```python
import struct
d = open("rx100_ram.bin", "rb").read()
BASE = 0xC3441000
u = lambda va, fmt: struct.unpack_from("<" + fmt, d, va - BASE)
assert d[4:8] == b"ORIL" and len(d) == 0x943000

T = 0xC3AA4148 if u(0xC3C66D5F, "B")[0] == 1 else 0xC3AA2448
for idx in range(15):
    print("matrix", idx, u(T + (0x48 if idx <= 7 else 0x370) + 18 * idx, "9h"))

# P: every aligned pointer to a W buffer that is followed by the valid flag
for lut in (0xC3AB5138, 0xC3AB578C):
    pat, o = struct.pack("<IH", lut, 1), -1
    while (o := d.find(pat, o + 1)) >= 0:
        if o % 4 == 0 and o >= 0x90:
            print(f"P @ {BASE + o - 0x90:#x}: matrix", struct.unpack_from("<9h", d, o - 0x90 + 0x0E))

# G: 96 words <= 1023 followed by the stock segment counts
pat, o = struct.pack("<9I", 2, 2, 3, 4, 4, 4, 4, 3, 3), -1
while (o := d.find(pat, o + 1)) >= 0:
    g = struct.unpack_from("<96I", d, o - 0x180) if o >= 0x180 else (9999,)
    if max(g) <= 1023:
        mode = d[o - 0x180 + 0xC71] if o - 0x180 + 0xC71 < len(d) else None
        print(f"G @ {BASE + o - 0x180:#x}: mode {mode}, gamma {g[:3]}..{g[-1]}")

print("default gamma", u(0xC3AA5BD0, "96H"), "segs", [u(0xC3AA5C90, "10H")[i] for i in (1, 0, 3, 2, 5, 4, 7, 6, 8)])
for t in (0xC3AA2D48, 0xC3AA3248, 0xC3AA3748):
    p = u(t, "1215b"); print(f"LUT source {t:#x} max |dY|,|dCb|,|dCr|", *[max(map(abs, p[i:i+405])) for i in (0, 405, 810)])
```

**Cross-check that settles the load address and the path:** the matrix at `P+0x0E` must equal
`MainMatrix` from `probe-mmio`, and the 405 words at `P+0x90` must equal the snapshot's LUT. Equal means
the direct path is active; different means this mode uses another path.
If the LUT source tables contain values outside [-64, 63], or `P` is not found, this analysis is wrong
somewhere: stop and re-trace before patching.
