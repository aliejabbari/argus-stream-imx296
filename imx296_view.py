#!/usr/bin/env python3
"""IMX296 viewer/logger + image-quality "betterizer" for Jetson Orin (JetPack 6.2).

Argus has NO ISP tuning file for the IMX296 (NDA-gated), so quality is improved with:
  * an Argus preset (denoise / edge-enhance / capped gain) applied to nvarguscamerasrc
  * software lens-shading (flat-field) correction  -- the open-tooling equivalent of ISP LSC
  * black-level subtraction and CLAHE local-contrast enhancement (mono-friendly)

Keys in the preview window:  r=record  s=snapshot  q/ESC=quit

Examples:
  ./imx296_view.py --preset quality
  ./imx296_view.py --make-flat 30 --no-display          # capture a flat-field (aim at a uniform white wall)
  ./imx296_view.py --flat captures/flatfield.png --clahe --black 8
  ./imx296_view.py --no-display --record --duration 10 --preset lowlight
"""
import argparse, os, sys, time, datetime
import numpy as np
import cv2

# Argus property presets (passed straight to nvarguscamerasrc).
PRESETS = {
    "none":     "",
    "quality":  'tnr-mode=2 tnr-strength=1.0 ee-mode=1 ee-strength=0.5 '
                'gainrange="1 8" ispdigitalgainrange="1 1" aeantibanding=1',
    "lowlight": 'tnr-mode=2 tnr-strength=1.0 '
                'gainrange="1 16" ispdigitalgainrange="1 4" aeantibanding=1',
    "fast":     'tnr-mode=1 ee-mode=0',
}

def cap_pipeline(w, h, fps, sensor, extra=""):
    return ("nvarguscamerasrc sensor-id=%d saturation=0 %s ! "
            "video/x-raw(memory:NVMM),width=%d,height=%d,framerate=%d/1 ! "
            "nvvidconv ! video/x-raw,format=BGRx ! videoconvert ! "
            "video/x-raw,format=BGR ! appsink drop=1 max-buffers=2"
            % (sensor, extra, w, h, fps))

def open_writer(path, w, h, fps):
    gst = ("appsrc ! video/x-raw,format=BGR ! videoconvert ! "
           "video/x-raw,format=BGRx ! nvvidconv ! "
           "video/x-raw(memory:NVMM),format=NV12 ! "
           "nvv4l2h264enc bitrate=8000000 insert-sps-pps=1 ! h264parse ! "
           "mp4mux ! filesink location=%s" % path)
    vw = cv2.VideoWriter(gst, cv2.CAP_GSTREAMER, 0, float(fps), (w, h), True)
    if vw.isOpened():
        return vw, "HW-H264"
    vw = cv2.VideoWriter(path, cv2.VideoWriter_fourcc(*"mp4v"), float(fps), (w, h), True)
    if vw.isOpened():
        return vw, "SW-mp4v"
    return None, None

def stamp():
    return datetime.datetime.now().strftime("%Y%m%d_%H%M%S")

def load_flat(path):
    """Build a per-pixel gain map from a flat-field image: gain = mean / flat."""
    flat = cv2.imread(path, cv2.IMREAD_GRAYSCALE)
    if flat is None:
        print("WARN: could not read flat-field", path); return None
    flat = flat.astype(np.float32)
    flat[flat < 1] = 1.0
    gain = float(flat.mean()) / flat
    gain = np.clip(gain, 0.2, 5.0).astype(np.float32)
    return cv2.merge([gain, gain, gain])      # 3-channel for BGR frames

def load_lsc_lut(path, w, h, normalize=True):
    """Build a full-res gain map from a libcamera ALSC luminance_lut JSON (e.g. RPi imx296_mono)."""
    import json
    d = json.load(open(path))
    lut = np.array(d["luminance_lut"], dtype=np.float32)
    cols = int(d.get("cols", 16)); rows = int(d.get("rows", len(lut)//cols))
    g = cv2.resize(lut.reshape(rows, cols), (w, h), interpolation=cv2.INTER_CUBIC)
    if normalize:
        g = g / float(g.min())          # center ~1.0 -> preserves overall brightness
    g = np.clip(g, 0.2, 5.0).astype(np.float32)
    return cv2.merge([g, g, g])

def main():
    ap = argparse.ArgumentParser(description="IMX296 viewer/logger + betterizer")
    ap.add_argument("--width", type=int, default=1456)
    ap.add_argument("--height", type=int, default=1088)
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--sensor", type=int, default=0)
    ap.add_argument("--preset", choices=list(PRESETS), default="quality",
                    help="Argus property preset (default: quality)")
    ap.add_argument("--argus", default="", help="extra nvarguscamerasrc props (appended after preset)")
    ap.add_argument("--black", type=int, default=0, help="subtract black level (0-64)")
    ap.add_argument("--flat", default="", help="flat-field PNG for lens-shading correction")
    ap.add_argument("--lsc-lut", dest="lsc_lut", default="",
                    help="apply a libcamera luminance_lut JSON (e.g. isp/imx296_mono_lsc.json)")
    ap.add_argument("--make-flat", type=int, default=0, metavar="N",
                    help="capture+average N frames into captures/flatfield.png, then exit")
    ap.add_argument("--clahe", action="store_true", help="CLAHE local-contrast enhancement")
    ap.add_argument("--color", dest="mono", action="store_false",
                    help="keep ISP color output (default: force true grayscale for the mono sensor)")
    ap.add_argument("--clip", type=float, default=2.0, help="CLAHE clip limit (default 2.0)")
    ap.add_argument("--outdir", default=os.path.expanduser("~/imx296-camera/captures"))
    ap.add_argument("--record", action="store_true")
    ap.add_argument("--duration", type=float, default=0)
    ap.add_argument("--no-display", dest="display", action="store_false")
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    extra = (PRESETS[args.preset] + " " + args.argus).strip()
    cap = cv2.VideoCapture(cap_pipeline(args.width, args.height, args.fps, args.sensor, extra),
                           cv2.CAP_GSTREAMER)
    if not cap.isOpened():
        print("ERROR: cannot open camera. Try: sudo systemctl restart nvargus-daemon"); return 1
    print("Argus props:", extra if extra else "(none)")

    # --- flat-field capture mode ---
    if args.make_flat > 0:
        acc = None; got = 0
        for _ in range(args.make_flat):
            ok, f = cap.read()
            if not ok: break
            g = cv2.cvtColor(f, cv2.COLOR_BGR2GRAY).astype(np.float32)
            acc = g if acc is None else acc + g; got += 1
        cap.release()
        if got == 0: print("no frames"); return 1
        flat = (acc / got).astype(np.uint8)
        out = os.path.join(args.outdir, "flatfield.png"); cv2.imwrite(out, flat)
        print("flat-field saved ->", out, " (avg of %d frames, mean=%.1f)" % (got, float(flat.mean())))
        return 0

    gainmap = load_flat(args.flat) if args.flat else None
    if args.lsc_lut:
        gainmap = load_lsc_lut(args.lsc_lut, args.width, args.height)
        print("lens-shading LUT:", args.lsc_lut)
    clahe = cv2.createCLAHE(clipLimit=args.clip, tileGridSize=(8, 8)) if args.clahe else None
    if gainmap is not None: print("lens-shading correction: ON (%s)" % (args.flat or args.lsc_lut))
    if clahe is not None:   print("CLAHE: ON clip=%.1f" % args.clip)
    if args.black:          print("black-level subtract:", args.black)

    def process(frame):
        if args.mono:
            frame = cv2.cvtColor(cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY), cv2.COLOR_GRAY2BGR)
        if args.black:
            frame = np.clip(frame.astype(np.int16) - args.black, 0, 255).astype(np.uint8)
        if gainmap is not None:
            frame = np.clip(frame.astype(np.float32) * gainmap, 0, 255).astype(np.uint8)
        if clahe is not None:
            g = clahe.apply(cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY))
            frame = cv2.cvtColor(g, cv2.COLOR_GRAY2BGR)
        return frame

    writer = wmode = recpath = None
    if args.record:
        recpath = os.path.join(args.outdir, "imx296_%s.mp4" % stamp())
        writer, wmode = open_writer(recpath, args.width, args.height, args.fps)
        print("REC ->", recpath, "(", wmode, ")")
    if args.display:
        cv2.namedWindow("IMX296", cv2.WINDOW_NORMAL); cv2.resizeWindow("IMX296", 1280, 960)

    n = 0; t0 = time.time(); tlast = t0; fps_disp = 0.0
    while True:
        ok, frame = cap.read()
        if not ok: print("read failed"); break
        frame = process(frame)
        n += 1
        if n % 10 == 0:
            now = time.time(); fps_disp = 10.0 / (now - tlast); tlast = now
        if writer is not None: writer.write(frame)
        if args.display:
            txt = "%dx%d  %.1f fps  %s%s%s" % (args.width, args.height, fps_disp,
                  ("REC " + wmode) if writer is not None else "live",
                  "  LSC" if gainmap is not None else "", "  CLAHE" if clahe is not None else "")
            d = frame.copy()
            for col, th in (((0, 0, 0), 4), (((0, 255, 0) if writer is not None else (255, 255, 255)), 2)):
                cv2.putText(d, txt, (12, 34), cv2.FONT_HERSHEY_SIMPLEX, 0.7, col, th, cv2.LINE_AA)
            cv2.imshow("IMX296", d)
            k = cv2.waitKey(1) & 0xFF
            if k in (ord('q'), 27): break
            elif k == ord('r'):
                if writer is None:
                    recpath = os.path.join(args.outdir, "imx296_%s.mp4" % stamp())
                    writer, wmode = open_writer(recpath, args.width, args.height, args.fps)
                    print("REC start ->", recpath, "(", wmode, ")")
                else:
                    writer.release(); writer = None; print("REC stop ->", recpath)
            elif k == ord('s'):
                sp = os.path.join(args.outdir, "imx296_%s.png" % stamp())
                cv2.imwrite(sp, frame); print("snapshot ->", sp)
        if args.duration and (time.time() - t0) >= args.duration: break

    if writer is not None: writer.release(); print("REC stop ->", recpath)
    cap.release()
    if args.display: cv2.destroyAllWindows()
    el = time.time() - t0
    print("done: %d frames in %.1fs (avg %.1f fps)" % (n, el, n / max(1e-6, el)))
    return 0

if __name__ == "__main__":
    sys.exit(main())
