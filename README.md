# IMX296 Camera — Jetson Orin Nano (JetPack 6.2)

Sony **IMX296** mono global-shutter sensor on the Orin Nano Developer Kit, over MIPI CSI.
Native resolution **1456×1088**, 10-bit, up to 60 fps (Python app 30 fps, C++ app 60 fps). Image is
**grayscale** (mono sensor) — this is correct, not a bug.

This folder contains the viewer/logger apps and this guide. The kernel driver and device
tree are already installed into the system (see **§6 What's installed**).

---

## 1. Quick start

**Live preview on the monitor** (run from a terminal *on the Jetson's own desktop*, with a
monitor + keyboard attached — NOT over SSH; see §5):

    cd ~/imx296-camera
    ./run_view.sh            # Python
    ./run_view.sh cpp        # C++

Keys in the window:  **r** = start/stop recording · **s** = PNG snapshot · **q / ESC** = quit.

**Headless capture over SSH** (no window, just record):

    python3 ~/imx296-camera/imx296_view.py --no-display --record --duration 10
    ~/imx296-camera/imx296_view             --no-display --record --duration 10

Output (MP4 + PNG) goes to `~/imx296-camera/captures/`.

---

## 2. Files

    imx296-camera/
    ├── README.md              this file
    ├── imx296_view.py         Python app — presets, flat-field LSC, CLAHE, record
    ├── imx296_view.cpp        C++ source — low-latency mono viewer (GRAY8, embedded LSC, sharpen)
    ├── imx296_view            compiled C++ binary  (rebuild: make)
    ├── Makefile
    ├── run_view.sh            local-display launcher for either app
    ├── isp/                   ISP tuning + lens-shading assets (see §7)
    │   ├── camera_overrides.isp        experimental IMX296 ISP tuning (INNO-MAKER)
    │   ├── install_isp.sh / rollback_isp.sh
    │   ├── imx296_mono_lsc.json        measured IMX296-mono lens-shading grid
    │   └── preview_argus_mono.sh       GRAY8 mono preview
    ├── docs/ISP_AND_TUNING.md  ISP & lens-shading deep-dive (params + sources)
    └── captures/              recordings and snapshots land here

Rebuild C++ after editing: `cd ~/imx296-camera && make`

---

## 3. Command-line flags (both apps)

    --width N --height N   frame size            (default 1456 x 1088)
    --fps N                frame rate            (default 30)
    --sensor N             camera index          (default 0)
    --record               start recording immediately
    --duration N           auto-stop after N seconds (0 = until 'q')
    --no-display           headless (no preview window) — required over SSH
    --outdir DIR           where to save         (default ~/imx296-camera/captures)
    --argus "<props>"      extra Argus properties, passed straight to nvarguscamerasrc (see §4)

---

## 4. Changing Argus parameters (exposure, gain, noise, etc.)

The camera goes through NVIDIA **Argus** (the `nvarguscamerasrc` GStreamer element). You can
tune it three ways:

### a) Easiest — the `--argus` flag (no code change)

    # fixed 10 ms exposure, unity analog + digital gain (manual/locked exposure)
    ./run_view.sh --argus 'exposuretimerange="10000000 10000000" gainrange="1 1" ispdigitalgainrange="1 1"'

    # allow more gain for a darker scene, strong temporal noise reduction
    ./run_view.sh --argus 'gainrange="1 16" tnr-mode=2 tnr-strength=1.0'

    # C++ version
    ./run_view.sh cpp --argus 'exposuretimerange="5000000 20000000"'

### b) Permanently — edit the pipeline string

In `imx296_view.py` (`cap_pipeline()`) or `imx296_view.cpp` (`cap_pipeline()`), the line:

    nvarguscamerasrc sensor-id=0 saturation=0 <extra> ! ...

Add properties right after `saturation=0`. (Rebuild C++ with `make`.)

### c) Quick test on the command line (no app)

    DISPLAY=:0 gst-launch-1.0 nvarguscamerasrc sensor-id=0 saturation=0 \
      exposuretimerange="10000000 10000000" gainrange="1 4" ! \
      'video/x-raw(memory:NVMM),width=1456,height=1088,framerate=30/1' ! nv3dsink

### Useful `nvarguscamerasrc` properties

| Property | Meaning | Example |
|---|---|---|
| `exposuretimerange` | exposure in **nanoseconds** "min max" (set min=max to lock) | `"10000000 10000000"` = 10 ms |
| `gainrange` | **analog** sensor gain "min max" (IMX296 ~1–24) | `"1 8"` |
| `ispdigitalgainrange` | ISP digital gain "min max" | `"1 1"` (no digital boost) |
| `exposurecompensation` | EV bias, −2.0 … 2.0 | `0.5` |
| `aelock` | lock auto-exposure (true/false) | `true` |
| `tnr-mode` | temporal noise reduction: 0 off, 1 fast, 2 high-quality | `2` |
| `tnr-strength` | NR strength −1 (default) … 1 | `1.0` |
| `ee-mode` | edge enhancement: 0 off, 1 fast, 2 high-quality | `1` |
| `saturation` | 0 … 2 — **keep 0 for this mono sensor** | `0` |
| `wbmode` | white balance preset (mono: irrelevant) | `0` |
| `aeantibanding` | 0 off, 1 auto, 2 50 Hz, 3 60 Hz | `1` |
| `sensor-mode` | force a sensor mode index (-1 = auto) | `0` |

See every property + range with:  `gst-inspect-1.0 nvarguscamerasrc`

---

## 5. Why the preview must run on the local monitor (not SSH)

Argus and `nvvidconv` need the **local EGL display**. Over SSH that display isn't reachable,
so a preview launched over SSH fails with `Failed to initialize EGLDisplay`. Therefore:

- **Preview window** → run from a terminal on the Jetson's desktop (monitor attached).
- **Over SSH** → use `--no-display --record` (headless logging works fine).

Same reason the hardware H.264 encoder (`nvv4l2h264enc`) only engages on the local session;
over SSH the apps automatically fall back to software `mp4v` (you'll see `SW-mp4v` vs `HW-H264`
in the log). Both produce valid MP4s.

---

## 6. What's installed in the system  (answer: yes, you can delete the driver files)

The camera works because these **system files** exist — they are owned by root and live in
system directories, not in this folder:

| File | Role |
|---|---|
| `/lib/modules/5.15.148-tegra/extra/nv_imx296.ko` | the sensor kernel driver |
| `/etc/modules-load.d/imx296.conf` | auto-loads the driver at boot |
| `/boot/dtb/tegra234-imx296-merged.dtb` | base device tree **with the camera baked in** |
| `FDT` line in `/boot/extlinux/extlinux.conf` | tells the bootloader to use that DTB |

**You do NOT need any loose driver/build files for the camera to keep working.** The original
driver source and the raw overlay (`*.dtbo`, `nv_imx296.c`, etc.) were only needed *once*, to
build the `.ko` and to merge the overlay into the DTB. They can be deleted. The 4 files above
are all that matter at runtime, and a normal user can't tamper with them (root-owned).

If you ever need to reinstall, the source lives on the PC at
`/home/jabbari/imx296-jetson-driver` (prebuilt `.ko` + `.dtbo` under `prebuilt/`).

---

## 7. ISP tuning (`camera_overrides.isp`) and lens shading

`nvarguscamerasrc` runs every frame through NVIDIA's **ISP** (AE, denoise, black level,
lens-shading, color). Its behaviour comes from a per-sensor **tuning file**. NVIDIA ships
**none** for the IMX296 and the tuning tools are NDA-gated, so by default Argus uses a generic
tuning (you'll see `imager: No override file found` in the daemon log).

What's publicly available is bundled here under `isp/`:

| File | What it is |
|---|---|
| `camera_overrides.isp` | experimental IMX296 tuning (INNO-MAKER): black level 3840, AE, tone curve; LSC off. Color-oriented — on a **mono** sensor only the black-level / AE / tone parts apply. |
| `install_isp.sh` / `rollback_isp.sh` | install to `/var/nvidia/nvcam/settings/` (with backup, cache clear, daemon restart) / revert |
| `imx296_mono_lsc.json` | the **measured IMX296-mono lens-shading grid** (Raspberry Pi libcamera) used by the software LSC |
| `preview_argus_mono.sh` | GRAY8 mono preview (forces grayscale in the pipeline) |

Install / revert the ISP override:

    ./isp/install_isp.sh      # -> /var/nvidia/nvcam/settings/, clears caches, restarts nvargus-daemon
    ./isp/rollback_isp.sh     # restore previous / remove

> **Current status: rolled back (not installed).** On this mono sensor it gave no clear win over
> the software corrections below; install it only to A/B test. When installed, the daemon log
> shows `imager: Found override file [...]`.

**For mono image quality, prefer the software corrections** in the apps (no NDA tuning needed):
measured lens-shading + black level + sharpening + CLAHE — see §9 (Python) and §10 (C++).
Full ISP/lens-shading reference, the lens-shading parameter tables, and sources are in
**`docs/ISP_AND_TUNING.md`**.

### Bypass the ISP entirely (raw sensor data)

If you want the unprocessed sensor output (e.g. for measurement/scientific use), skip Argus
and read raw via V4L2 — **no ISP at all**:

    # raw 10-bit capture, 10 frames, no ISP
    v4l2-ctl -d /dev/video0 \
      --set-fmt-video=width=1456,height=1088,pixelformat=RG10 \
      --set-ctrl bypass_mode=0 --stream-mmap --stream-count=10 \
      --stream-to=raw_frames.raw

The apps in this folder use the Argus (ISP) path because it gives clean, ready-to-view frames.

---

## 8. Troubleshooting

| Symptom | Fix |
|---|---|
| `cannot open camera` / `CaptureSession` error | `sudo systemctl restart nvargus-daemon` (a stale daemon or another process holds the camera) |
| `Failed to initialize EGLDisplay` | you ran the preview over SSH — run it on the Jetson's monitor, or use `--no-display` |
| image is purple/magenta | a `saturation=0` got dropped — the sensor is mono |
| only `SW-mp4v` when recording | expected over SSH; HW encoder needs the local session |
| `module verification failed ... tainting kernel` in dmesg | normal for an unsigned out-of-tree module |
| no `/dev/video0` after a kernel/JetPack update | the merged DTB / module may need rebuilding — source on PC at `/home/jabbari/imx296-jetson-driver` |

---

## 9. Image-quality "betterizer" (no ISP tuning file needed)

The IMX296 has **no Argus ISP tuning file** (NDA-gated — see `docs/ISP_AND_TUNING.md`), so
`imx296_view.py` improves quality directly:

- `--preset quality|lowlight|fast|none`  Argus denoise/edge/gain preset (default `quality`)
- `--make-flat N`   capture an N-frame flat field → `captures/flatfield.png` (aim at a uniform white wall, slightly defocused)
- `--flat FILE`     software **lens-shading / vignetting** correction from that flat field
- `--black N`       subtract black level (try 4-16)
- `--clahe [--clip C]`  CLAHE local-contrast enhancement (mono-friendly)

Recommended:
```bash
./imx296_view.py --make-flat 30 --no-display          # once, against a uniform white surface
./run_view.sh --preset quality --flat captures/flatfield.png --black 8 --clahe
```
Full background, the `camera_overrides.isp` install procedure, and the raw-V4L2 bypass are in
**`docs/ISP_AND_TUNING.md`**.

---

## 10. Low-latency C++ app (mono, LSC + sharpen)

`imx296_view.cpp` is rebuilt as a **minimum-delay mono** viewer:
- native **GRAY8** Argus pipeline (no color path → can't tint green, 1/3 the data)
- single-buffer drop appsink (always newest frame), default **60 fps**
- in-place single-channel processing, preallocated buffers
- **embedded measured IMX296-mono lens-shading** correction (no file needed)
- **unsharp-mask sharpening**, optional CLAHE, HW-H.264 recording

Measured on-device: full quality (LSC+sharpen) holds **~60 fps, ~11.5 ms/frame**.

Run on the Jetson monitor:
```bash
make                                 # rebuild after edits
./run_view.sh cpp                    # default: LSC on, sharpen 1.0, 60 fps
./run_view.sh cpp --lsc-strength 0.7 --sharp 1.5     # gentler shading, stronger sharpen
./run_view.sh cpp --no-lsc --sharp 0                 # absolute lowest latency (~0 ms proc)
```
Flags: `--width --height --fps --sensor --record --duration --no-display`
`--no-lsc --lsc-strength X --black N --sharp A --sharp-sigma S --clahe --clip C --argus "..."`

Tuning notes:
- **Lens shading**: embedded grid is from the RPi GS lens; `--lsc-strength` dials it (try 0.6–1.0
  for your lens) or `--no-lsc` to disable. The grid is center-normalized so exposure is preserved.
- **Sharpness**: `--sharp` is unsharp-mask amount (0.5 subtle … 2.0 strong); `--sharp-sigma`
  sets the radius (1.0 fine detail … 2.5 coarse). ISP edge-enhance (`ee-mode`) is left off to
  avoid double-sharpening halos — control it in software here.
- The Python `imx296_view.py` remains the feature/record tool (flat-field capture, presets);
  the C++ app is the low-latency live viewer.
