# IMX296 + Argus ISP tuning & image-quality guide (JetPack 6.2)

## TL;DR
NVIDIA provides **no ISP tuning file** for the IMX296, and the tuning tools are **NDA-gated**
(partners only). On this Jetson, Argus confirms it at every stream start:
`---- imager: No override file found. ----` and `Could not map module to ISP config string`.
So we improve quality with (a) Argus runtime presets and (b) software corrections in
`imx296_view.py`. A real `camera_overrides.isp` would need a camera partner (D3, Leopard Imaging).

## 1. The ISP tuning file — facts
- NVIDIA's Camera Core ships ISP configs only for **reference** sensors (OV5693); tuning tools
  are **not** in the public BSP. [NVIDIA r36.4 Dev Guide]
- A valid `camera_overrides.isp` is **NDA-gated**; NVIDIA grants the calibration tools to ODMs
  (D3 Engineering, Leopard Imaging). Staff guidance: "contact your sensor/camera partner."
  [NVIDIA forums 62332, 347580, 196401; RidgeRun Jetson ISP Control]
- No vendor (Arducam, VEYE, Leopard, RPi GS) was found publicly shipping an `.isp` for the
  IMX296 **mono** variant on Jetson — you must request one.

## 2. If you obtain an .isp — how to install it
Argus search paths (first match wins): `/Calib/`, `/data/nvcam/settings/`,
`/opt/nvidia/nvcam/settings/`, `/var/nvidia/nvcam/settings/` (canonical). Names: generic
`camera_overrides.isp` or a sensor-model-derived name.
```bash
sudo rm -f /var/nvidia/nvcam/settings/nvcam_cache_*.bin /var/nvidia/nvcam/settings/serial_no_*.bin
sudo cp camera_overrides.isp /var/nvidia/nvcam/settings/
sudo chmod 664 /var/nvidia/nvcam/settings/camera_overrides.isp
sudo chown root:root /var/nvidia/nvcam/settings/camera_overrides.isp
sudo systemctl restart nvargus-daemon
```
The file is **plain ASCII key=value** text and hand-editable. Lens shading lives in a
`lensShading.*` block (`enableLSC=TRUE`, `ctrlPointsCount`, `ctrlPoints[i].cct`,
per-channel `controlPointR[x][y]` grids), but producing physically-correct grid values needs
the NDA tools. [RidgeRun/Leopard IMX477 file; Daxbot IMX290 file]

## 3. Mono-sensor specifics
- **Inert** on a mono sensor: AWB and color correction (`setAwbMode`, `setWbGains`,
  `setColorCorrectionMatrix`, `setColorSaturation`) — no chroma to act on. Keep `saturation=0`.
- **Still relevant**: lens shading (vignetting), black level, denoise/TNR, tone curve.
- On Orin, mono ISP tuning means **removing `demosaic.v5.family.use=CCCC`** (that was the old
  Xavier approach) and consulting a partner for tone-curve work. [NVIDIA forum 299757]

## 4. Betterize WITHOUT a tuning file (what this project does)
### a) Argus presets  (`--preset`)
| preset | effect |
|---|---|
| `quality` (default) | TNR high-quality + edge-enhance, analog gain capped 1-8, no digital gain |
| `lowlight` | strong TNR, gain up to 16, digital gain up to 4 |
| `fast` | TNR fast, no edge-enhance (lowest latency) |
| `none` | nothing extra |
Add ad-hoc props with `--argus '...'` (appended after the preset).

### b) Software lens-shading (flat-field) correction  — the open LSC substitute
1. Aim the camera at an **evenly lit, uniform white surface**, slightly **defocused**.
2. Capture a flat field:  `./imx296_view.py --make-flat 30 --no-display`
   (writes `captures/flatfield.png` = average of 30 frames)
3. Use it:  `./imx296_view.py --flat captures/flatfield.png`
   Per-pixel gain = mean(flat)/flat, clipped to [0.2, 5.0] — flattens vignetting.

### c) Black level + local contrast
- `--black N`   subtract a black-level offset (try 4-16; shoot a dark frame to estimate).
- `--clahe [--clip C]`  CLAHE local-contrast enhancement on the luma (great for mono).

### Recommended "good image" command
```bash
./run_view.sh --preset quality --flat captures/flatfield.png --black 8 --clahe
```
Note: flat-field + CLAHE are CPU ops (~10 fps headless). Preset-only stays at ~30 fps;
on the local monitor session with the HW encoder + MAXN clocks the full chain is faster.

## 5. Or bypass the ISP entirely (raw)
Argus always runs frames through the ISP. For unprocessed data (no AE/LSC/denoise), read raw
via V4L2 — for the mono IMX296 this is single-channel RAW10:
```bash
v4l2-ctl -d /dev/video0 --set-fmt-video=width=1456,height=1088,pixelformat=RG10 \
  --set-ctrl bypass_mode=0 --stream-mmap --stream-count=10 --stream-to=raw.raw
```
Then do your own black-level / shading / tone processing offline.

## Sources
- NVIDIA Jetson Linux r36.4 Developer Guide — Camera Software Development Solution
- NVIDIA Argus API: IAutoControlSettings
- NVIDIA Developer Forums: 62332, 157754, 347580, 196401, 299757, 239162
- RidgeRun: NVIDIA Jetson ISP Control; Sony IMX296 Linux Driver
- Arducam: Fix Red Tint with ISP Tuning (install procedure)
- Example .isp schemas: RidgeRun/Leopard IMX477, Daxbot IMX290 (GitHub)

## 6. INSTALLED: INNO-MAKER experimental IMX296 override
Source: github.com/INNO-MAKER/cam-imx296raw-trigger (unified binary 2026-06-15, k5.15.148).
Copied to `~/imx296-camera/isp/` (camera_overrides.isp + install/rollback/preview scripts).

**Status: rolled back / not installed** (install with `isp/install_isp.sh`; when installed the
Argus log shows `imager: Found override file [...]`). It is **experimental** (derived from RidgeRun IMX477 +
RPi IMX296 libcamera: black_level=3840, daylight CCM, AE mean target 80, tone curve; LSC OFF).
For a mono sensor the color/CCM/AWB parts are inert; the useful parts are black level, AE, tone.
Because LSC is off it does NOT fix vignetting — keep using the software flat-field (`--flat`).

Roll back (restore previous / remove):
    ~/imx296-camera/isp/rollback_isp.sh
Re-install:
    ~/imx296-camera/isp/install_isp.sh        # then it clears caches + restarts the daemon
A/B test it: capture a clip with it installed, run rollback_isp.sh, capture again, compare.

Mono preview trick (alternative to saturation=0): `~/imx296-camera/isp/preview_argus_mono.sh`
forces GRAY8 to drop any AWB/CCM color cast.

## 7. IMX296 lens-shading parameters (researched from the net)

Real, public IMX296 lens-shading data exists in **two formats**:

### A) NVIDIA `lensShading.*` (in the INNO-MAKER .isp here) — radial falloff, NOT measured
`isp/camera_overrides.isp` carries a generic radial model, currently DISABLED:
`ap15Function.lensShading=FALSE`, `lensShading.correction_type.enableLSC=FALSE`,
`lensShading.falloff_PointsCount=6`, `lensShading.falloff_factor=20`,
`lensShading.falloff.{Preview,Still,Video}[0..5] = {radius, value}` with
`{1,20},{2,20},{4,20},{8,20},{16,30},{32,30}`. These are placeholders, not a calibration.
Turning LSC on here needs real `controlPointR/Gr/Gb/B[x][y]` grids, which require NVIDIA's
NDA tuning tools — so we don't use this path.

### B) Raspberry Pi libcamera `imx296_mono.json` — REAL measured grid (what we use)
Source: `raspberrypi/libcamera` `src/ipa/rpi/vc4/data/imx296_mono.json` (Pi4/VC4).
ALSC params: `omega=1.3, luminance_strength=0.5, sigma=0.005`, `black_level=3840`.
`luminance_lut` = **16 cols x 12 rows = 192 gains**, center ~1.07 → corner **1.309**
(≈31% vignetting falloff). For a MONO sensor only `luminance_lut` matters (the
`calibrations_Cr/Cb` color tables are ignored). The Pi5/pisp file uses a 32x32 grid,
`luminance_strength=0.8, sigma=0.0007`, corner up to 1.49.

Saved here as `isp/imx296_mono_lsc.json`. **Apply it in software (no ISP/NDA needed):**
```bash
./run_view.sh --preset quality --lsc-lut isp/imx296_mono_lsc.json
# headless:
./imx296_view.py --no-display --record --duration 10 --lsc-lut isp/imx296_mono_lsc.json
```
The app upsamples the 16x12 grid to full resolution (bicubic) and multiplies each frame,
normalized so the image centre stays ~1.0 (preserves exposure while flattening corners).

> Note: this profile was measured on the Raspberry Pi GS camera's lens. If your lens
> differs, it's a good starting point; for an exact match, capture your own flat field
> (`--make-flat 30`) and use `--flat` instead.

Sources: raspberrypi/libcamera imx296_mono.json (vc4 & pisp); libcamera ALSC tuning docs;
RPi forum threads on IMX296 mono LSC tuning; INNO-MAKER cam-imx296raw-trigger .isp.
