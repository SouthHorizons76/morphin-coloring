# Morphin Coloring

An OBS filter that reproduces AMD Adrenalin's **Custom Color** (brightness, contrast, saturation, hue,
color temperature) and **Display Color Enhancement → Dynamic Contrast**, so your stream or recording can
look the way your screen does.

Windows, OBS Studio 32 or later (64-bit).

## Install

1. Download `morphin-coloring-<version>-windows-x64.zip` from [Releases](../../releases/latest).
2. Extract it anywhere and double-click `install.cmd`. It copies the plugin to
   `C:\ProgramData\obs-studio\plugins\morphin-coloring`. No admin rights needed.
3. Restart OBS. Right-click a source → **Filters** → **+** under Effect Filters → **Morphin Coloring**.

To install by hand instead, copy the `morphin-coloring` folder from the zip into
`C:\ProgramData\obs-studio\plugins\`. To uninstall, delete that folder.

## Using it

Enter the same values you use in Adrenalin. Temperature 6500 K, brightness 0, hue 0, contrast 100 and
saturation 100 leave the image unchanged.

Dynamic Contrast reacts to what is on screen, frame by frame, like the driver feature. It is an
approximation (see below), so expect it to be close, not identical.

## How accurate is it

**Custom Color** follows AMD's own math:

| Setting | Behavior |
|---|---|
| Brightness −100..100 | → −25..25, /100 → offset ±0.25 |
| Contrast 0..200 | → 50..150, /100 → gain 0.5..1.5 (pure gain, no mid-grey pivot) |
| Saturation 0..200 | → 0..2.0 |
| Hue −30..30 | degrees |
| CSC | `calculate_rgb_matrix_legacy` with AMD's 18 constants (0.701, 0.236568, …) |
| Color temperature | AMD's 91-entry white-point table, 1000–10000 K in steps of 50 (X50 = integer average of neighbours), CAT02 adaptation from D65, scaled down if any row sum exceeds 1 |
| Precision | Every coefficient quantized like the hardware registers (S2.13: clamp ±3, truncate at 1/8192) |

Pipeline order, as on the GPU: degamma → temperature (linear light) → regamma → output CSC.

The math comes from AMD's open-source Display Core color module (`modules/color/color.c`, removed from
Linux in 2017; still in the 3mdeb/meta-amd patch archive), checked against the current Windows driver on an
RX 9070 XT.

**Dynamic Contrast is an approximation.** AMD runs it in display firmware. This filter follows the same
general stages:

- 64-bin luma histogram → 64-segment piecewise-linear curve (65 points)
- scene-change detection from the histogram difference (fast ramp on a cut)
- static-content hold after 30 unchanged frames
- strength scaled by a mean-luma gain (eased off on very dark or very bright scenes)
- slope limit through clip-limited redistribution (slope stays between about 0.45 and 1.8)
- temporal ramp whose step grows with the curve difference

AMD's exact tuning isn't public, so the constants are my own choices.

## Building

```
build.cmd           builds build\morphin-coloring.dll and runs tests\math_test.c
build.cmd install   also copies it to %ProgramData%\obs-studio\plugins\morphin-coloring
build.cmd package   also makes the release zip in build\
```

Needs VS 2022 Build Tools, Python, and OBS installed at `C:\Program Files\obs-studio`. `obs.lib` is
generated from the installed `obs.dll`; the headers in `third_party/libobs` come from OBS 32.2.2. Rebuild
after an OBS major update.

## License

GPL-2.0 (see `LICENSE`), since the plugin builds against OBS's `libobs`, which is GPL-2.0. The headers in
`third_party/libobs` are OBS's own, under the same license. The white-point table and CSC constants come
from AMD's Display Core code, used under the MIT license: see `NOTICE`.

Not affiliated with or endorsed by AMD. AMD, Radeon and Adrenalin are trademarks of Advanced Micro Devices, Inc.
