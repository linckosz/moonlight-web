"""Balanced preset bench: which stream size, once upscaled by MWSR, comes closest to the
client screen's own picture at the Auto bitrate of its size (preset plan §6).

    py -E -X utf8 ratio.py --client-geo 2560x1440 --ratios 1,1.1,1.15,1.2,1.25,1.333 \
        --rules lan,internet --vdd-device \\\\.\\DISPLAY30 --display-index 1 \
        --host-url https://127.0.0.1:8443/ --client-cdp 9424 --out runs\\R-1440 --scenes main

    py -E -X utf8 ratio.py --client-geo 2560x1440 --dry      # the points, touching nothing

Unlike driver.py, the host's screen is NOT made for the stream: the content page runs on
an existing virtual screen (Bruno's "VDD by MTT", a native host card of its own) at the
client's size C, and the stream asks Custom S, a box the native host fits that screen in,
scaled down by its own GPU — what a Balanced stream of a real 1440p display gets. So the
page and its barcode are drawn at C and arrive at S (tap.js and common.read_bar read the
barcode with C's cells, scaled), and score_ratio.py upscales each frame back to C.

The virtual screen's mode is set to C only when it is not already, and put back at the
end (this script never changes the mode of a physical display: VDD only, see the guard).
Everything else is driver.py's: the watch on the screen, the barcode checks, the content
Chrome, the tap, the incidents.
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import json
import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nowin  # noqa: E402,F401  no child console window, ever
import driver as dv  # noqa: E402
import common as cm  # noqa: E402

drive = dv.drive
user32 = ctypes.windll.user32


# ── the Auto bitrate (frontend/js/util/AutoBitrate.js, computeAutoBitrate) ─────────────
def auto_mbps(w, h, lan):
    p = (w * h) / (1920 * 1080)
    m = 20 * p ** 0.8 if lan else 9.5 * p ** 0.75
    x = m - 1e-9
    m = math.ceil(x / 5) * 5 if x > 30 else math.ceil(x)
    return max(1, min(150, m))


def stream_size(cw, ch, r):
    """Balanced's frame for this ratio, as presetBox makes it: lines down to a multiple of
    8 (never under 1080 or the screen's own), the nearest even width at 16:9."""
    floor = min(ch, 1080)
    h = max(floor, int(ch / r) // 8 * 8) & ~1
    return int(round(h * 16 / 9 / 2)) * 2, h


# ── the client ───────────────────────────────────────────────────────────────────────
CLIENT_PROFILE = os.environ.get("MW_BENCH_CLIENT_PROFILE", os.path.join(dv.HERE, ".chrome-client"))


def start_client(luid, port):
    """The lab client Chrome: its own profile, pinned to a GPU, headless (no window on the
    desk's screens), certificate of the --dev accepted."""
    import subprocess
    import urllib.request
    os.makedirs(CLIENT_PROFILE, exist_ok=True)
    args = [dv.CHROME, "--headless=new", "--user-data-dir=" + CLIENT_PROFILE, "--use-adapter-luid=" + luid,
            "--mute-audio", "--no-first-run", "--no-default-browser-check", "--ignore-certificate-errors",
            "--disable-features=Translate,CalculateNativeWinOcclusion", "--disable-backgrounding-occluded-windows",
            "--disable-renderer-backgrounding", "--disable-background-timer-throttling",
            "--remote-debugging-port=%d" % port, "--window-size=1920,1080", "about:blank"]
    p = subprocess.Popen(args)
    end = time.time() + 20
    while time.time() < end:
        try:
            urllib.request.urlopen("http://127.0.0.1:%d/json/version" % port, timeout=2).read()
            return p
        except Exception:  # noqa: BLE001
            time.sleep(0.4)
    raise SystemExit("no client CDP on %d" % port)


def stop_client():
    import subprocess
    for pid in dv.chrome_pids(CLIENT_PROFILE):
        subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True, creationflags=0x08000000)


# ── the virtual screen ───────────────────────────────────────────────────────────────
class DEVMODEW(ctypes.Structure):
    _fields_ = [("dmDeviceName", wt.WCHAR * 32), ("dmSpecVersion", wt.WORD), ("dmDriverVersion", wt.WORD),
                ("dmSize", wt.WORD), ("dmDriverExtra", wt.WORD), ("dmFields", wt.DWORD),
                ("dmPositionX", wt.LONG), ("dmPositionY", wt.LONG), ("dmDisplayOrientation", wt.DWORD),
                ("dmDisplayFixedOutput", wt.DWORD), ("dmColor", ctypes.c_short), ("dmDuplex", ctypes.c_short),
                ("dmYResolution", ctypes.c_short), ("dmTTOption", ctypes.c_short), ("dmCollate", ctypes.c_short),
                ("dmFormName", wt.WCHAR * 32), ("dmLogPixels", wt.WORD), ("dmBitsPerPel", wt.DWORD),
                ("dmPelsWidth", wt.DWORD), ("dmPelsHeight", wt.DWORD), ("dmDisplayFlags", wt.DWORD),
                ("dmDisplayFrequency", wt.DWORD), ("dmICMMethod", wt.DWORD), ("dmICMIntent", wt.DWORD),
                ("dmMediaType", wt.DWORD), ("dmDitherType", wt.DWORD), ("dmReserved1", wt.DWORD),
                ("dmReserved2", wt.DWORD), ("dmPanningWidth", wt.DWORD), ("dmPanningHeight", wt.DWORD)]


class DISPLAY_DEVICEW(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("DeviceName", wt.WCHAR * 32), ("DeviceString", wt.WCHAR * 128),
                ("StateFlags", wt.DWORD), ("DeviceID", wt.WCHAR * 128), ("DeviceKey", wt.WCHAR * 128)]


def adapter_string(device):
    i = 0
    while True:
        dd = DISPLAY_DEVICEW()
        dd.cb = ctypes.sizeof(dd)
        if not user32.EnumDisplayDevicesW(None, i, ctypes.byref(dd), 0):
            return ""
        if dd.DeviceName == device:
            return dd.DeviceString
        i += 1


def current_mode(device):
    dm = DEVMODEW()
    dm.dmSize = ctypes.sizeof(dm)
    if not user32.EnumDisplaySettingsW(device, -1, ctypes.byref(dm)):  # ENUM_CURRENT_SETTINGS
        raise drive.PassFailed("no current mode for %s" % device)
    return dm.dmPelsWidth, dm.dmPelsHeight


def set_mode(device, w, h):
    dm = DEVMODEW()
    dm.dmSize = ctypes.sizeof(dm)
    dm.dmPelsWidth, dm.dmPelsHeight = w, h
    dm.dmFields = 0x180000  # DM_PELSWIDTH | DM_PELSHEIGHT
    r = user32.ChangeDisplaySettingsExW(device, ctypes.byref(dm), None, 0, None)  # dynamic: not saved
    if r != 0:
        raise drive.PassFailed("%s refused %dx%d (%d)" % (device, w, h, r))


def restore_mode(device):
    """Back to the mode the registry holds: the change above was never saved."""
    user32.ChangeDisplaySettingsExW(device, None, None, 0, None)


def vdd_monitor(device, w, h):
    for m in dv.monitors():
        if m["dev"] == device:
            if (m["w"], m["h"]) != (w, h):
                raise drive.PassFailed("%s is %dx%d, not %dx%d" % (device, m["w"], m["h"], w, h))
            return m
    raise drive.PassFailed("no screen %s (have %s)" % (device, [m["dev"] for m in dv.monitors()]))


# ── one point ────────────────────────────────────────────────────────────────────────
def check_bars_scaled(run, src_h):
    import numpy as np
    meta = json.load(open(os.path.join(run, "meta.json"), encoding="utf-8"))
    out = []
    for fr in meta["frames"]:
        b = np.fromfile(os.path.join(run, "frame-%06d.raw" % fr["idx"]), dtype=np.uint8)
        w, h = fr["vis"]["w"], fr["vis"]["h"]
        off, stride = fr["layout"][0]["offset"], fr["layout"][0]["stride"]
        y = b[off:off + stride * h].reshape(h, stride)[:, :w]
        out.append((fr["idx"], cm.read_bar(y, src_h)))
    return out, [(fr["vis"]["w"], fr["vis"]["h"]) for fr in meta["frames"]]


def windows_display_number(device):
    """What Windows Settings numbers @p device: its GDI index's rank among the attached
    displays, counting from 1 — the native host's own rule (WindowsProbe.cpp)."""
    names = [m["dev"] for m in dv.monitors()]
    idx = sorted(names, key=lambda n: int("".join(c for c in n if c.isdigit()) or 0))
    return idx.index(device) + 1 if device in idx else 0


def pick_display(cl, a):
    """The virtual screen's card: by its Windows number when --display-index is not given."""
    if a.display_index >= 0:
        return cl.pick_tile("display", index=a.display_index)
    want = "Display %d" % windows_display_number(a.vdd_device)
    for k in range(8):
        card, app = cl.pick_tile("display", index=k, tries=1)
        if app.get("name") == want:
            return card, app
    raise drive.PassFailed("no card named %r for %s" % (want, a.vdd_device))


def tag_of(a, cw, ch, sw, sh, rule, kbps):
    return "C%dx%d-S%dx%dp%d-%s-%s-%05d" % (cw, ch, sw, sh, a.fps, a.codec, rule, kbps)


def one(cl, content, a, cw, ch, sw, sh, rule, kbps, out):
    tag = tag_of(a, cw, ch, sw, sh, rule, kbps)
    run = os.path.join(out, tag)
    if os.path.exists(os.path.join(run, "run.json")):
        print(tag, "done already")
        return
    scenes, seq = dv.plan(a.scenes, "%dx%d" % (cw, ch), a.fps, ch)
    cl.navigate(a.host_url)
    cl.apply_settings(dv.settings_for(sw, sh, a.fps, kbps, a.codec))
    dv.ensure_tap(cl)
    if not cl.wait_library(tries=15):
        raise drive.PassFailed("no host card on the client page (PIN page?)")
    # the barcode is drawn at C and arrives at S
    cl.eval("window.__mwTap.srcH = %d" % ch)
    card, app = pick_display(cl, a)
    mon = vdd_monitor(a.vdd_device, cw, ch)
    t_launch = time.time()
    cl.launch(card, app)
    cl.wait_picture(timeout=45)
    watch = dv.Watch(mon)
    tapst = None

    def tap_ok():
        s = dv.tap_state(cl)
        if s and s.get("bad"):
            raise dv.BadPicture(s["bad"])

    try:
        try:
            content.start(mon, watch=watch)
            watch.check()
            st = json.loads(content.ev("JSON.stringify(mw.state())"))
            if st["W"] != cw or st["H"] != ch:
                raise drive.PassFailed("content page is %sx%s (dpr %s) on %s, not %dx%d"
                                       % (st["W"], st["H"], st["dpr"], mon, cw, ch))
            content.ev("mw.rate(%d)" % a.fps)
            content.ev("mw.load(%s).then(r => JSON.stringify(r))" % json.dumps(
                [{k: v for k, v in s.items()} for s in scenes]), await_promise=True)
            content.ev("mw.grey()")
            watch.nap(1.5)
            content.topmost()
            first_bar = dv.start_recording(cl, watch)
            watch.nap(1.0)
            timeline = []
            for sid, dur in seq:
                timeline.append((sid, time.time()))
                content.ev("mw.show(%d)" % sid)
                watch.nap(dur, tap_ok)
                content.ev("mw.grey()")
                watch.nap(1.0, tap_ok)
            end_state = json.loads(content.ev("JSON.stringify(mw.state())"))
            tapst = json.loads(cl.eval("JSON.stringify(window.__mwTap.disarm())") or "null")
            watch.check()
        except (dv.Foreign, dv.BadPicture) as e:
            cl.eval("window.__mwTap && window.__mwTap.wipe(%s)" % json.dumps(type(e).__name__))
            raise
        finally:
            if tapst is None:
                try:
                    cl.eval("window.__mwTap && (window.__mwTap.disarm(), window.__mwTap.wipe('run aborted'))")
                except Exception:  # noqa: BLE001
                    pass
            content.stop()
        stats = cl.stats()
    finally:
        cl.stop()
        watch.stop()
    if watch.hits:
        raise dv.Foreign("other window(s) on the virtual screen: %s" % json.dumps(watch.hits))
    if tapst.get("bad") or any(b is None for _, b in tapst.get("bars", [])):
        cl.eval("window.__mwTap.wipe('bad bar')")
        raise dv.BadPicture("barcode missing: %s %s" % (tapst.get("bad"), tapst.get("bars")))
    if not tapst.get("chunks"):
        raise drive.PassFailed("tap recorded nothing: %r" % (tapst,))
    os.makedirs(run, exist_ok=True)
    fl = dv.pull(cl, run, tag)
    cl.eval("window.__mwTap.wipe('pulled')")
    bars, sizes = check_bars_scaled(run, ch)
    if not bars or any(v is None for _, v in bars):
        dv.wipe_run(run, "offline barcode check failed: %s" % bars)
        raise dv.BadPicture("offline barcode check failed: %s" % bars)
    if any(s != (sw, sh) for s in sizes):
        # the host streamed another size than asked: the point says nothing about S
        dv.wipe_run(run, "frames are %s, not %dx%d" % (sorted(set(sizes)), sw, sh))
        raise drive.PassFailed("frames are %s, not %dx%d" % (sorted(set(sizes)), sw, sh))
    spec = {"W": sw, "H": sh, "CW": cw, "CH": ch, "ratio": round(ch / sh, 4), "rule": rule,
            "fps": a.fps, "kbps": kbps, "codec": a.codec, "scenes": scenes, "seq": seq,
            "monitor": mon, "content_state": end_state, "tap": tapst, "flush": str(fl)[:300],
            "overlay": stats, "launched": t_launch, "timeline": timeline, "first_bar": first_bar,
            "bars": bars, "watch_notes": watch.notes, "protections": 3}
    if not os.path.exists(os.path.join(run, "bitstream.bin")):
        raise drive.PassFailed("collector got no bitstream for %s (flush said %s)" % (tag, str(fl)[:200]))
    json.dump(spec, open(os.path.join(run, "run.json"), "w", encoding="utf-8"), indent=1)
    print(tag, "ok", tapst.get("chunks"), "chunks", tapst.get("bytes"), "bytes, bars", [v for _, v in bars], flush=True)


# ── all points ───────────────────────────────────────────────────────────────────────
def points(a):
    cw, ch = map(int, a.client_geo.split("x"))
    out = []
    for rule in a.rules.split(","):
        for r in [float(x) for x in a.ratios.split(",")]:
            sw, sh = stream_size(cw, ch, r)
            out.append((rule, r, sw, sh, auto_mbps(sw, sh, rule == "lan") * 1000))
    return cw, ch, out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--client-geo", required=True, help="C, the client's screen and the host's (e.g. 2560x1440)")
    ap.add_argument("--ratios", default="1,1.1,1.15,1.2,1.25,1.333")
    ap.add_argument("--rules", default="lan,internet", help="the Auto bitrate rules to stream each size at")
    ap.add_argument("--fps", type=int, default=60)
    ap.add_argument("--codec", default="hevc")
    ap.add_argument("--vdd-device", default=os.environ.get("MW_BENCH_VDD", ""),
                    help="the virtual screen's GDI name (\\\\.\\DISPLAYn)")
    ap.add_argument("--display-index", type=int, default=-1,
                    help="that screen's card among the native host's displays (pick_tile 'display')")
    ap.add_argument("--host-url", default="")
    ap.add_argument("--client-cdp", type=int, default=9424)
    ap.add_argument("--content-luid", default="0,89259")
    ap.add_argument("--scenes", default="main")
    ap.add_argument("--out", default="")
    ap.add_argument("--allow-nvidia-overlay", action="store_true")
    ap.add_argument("--allow-handwriting-canvas", action="store_true")
    ap.add_argument("--pair-dev", action="store_true")
    ap.add_argument("--start-client", default="",
                    help="LUID (high,low) to start the headless client Chrome on, stopped at the end")
    ap.add_argument("--dry", action="store_true", help="print the points and leave")
    ap.add_argument("--list-displays", action="store_true",
                    help="list the native host's display cards (for --display-index) and leave")
    a = ap.parse_args()
    cw, ch, pts = points(a)
    for rule, r, sw, sh, kbps in pts:
        print("%-8s x%.3f  S %dx%d  %d kbps" % (rule, r, sw, sh, kbps))
    if a.dry:
        return
    if a.list_displays:
        if a.start_client:
            start_client(a.start_client, a.client_cdp)
        try:
            cl = drive.Driver(a.client_cdp)
            if a.pair_dev:
                print("pairing:", dv.pair_dev(cl, a.host_url), flush=True)
            cl.navigate(a.host_url)
            cl.wait_library(tries=15)
            for k in range(8):
                try:
                    card, app = cl.pick_tile("display", index=k)
                except Exception:  # noqa: BLE001  no more displays
                    break
                print("display index %d: app %s %r" % (k, app.get("appId"), app.get("name")), flush=True)
        finally:
            if a.start_client:
                stop_client()
        return
    if not (a.vdd_device and a.host_url and a.out):
        raise SystemExit("--vdd-device, --host-url and --out are needed")
    # never the mode of a physical display: a virtual one only
    adapter = adapter_string(a.vdd_device)
    if "virtual" not in adapter.lower():
        raise SystemExit("%s is %r, not a virtual display: refused" % (a.vdd_device, adapter))
    if a.allow_nvidia_overlay:
        dv.ALLOWED.add(dv.NVIDIA_OVERLAY)
    if a.allow_handwriting_canvas:
        dv.ALLOW_INK.append(True)
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if os.path.exists(os.path.join(out, "STOPPED.json")):
        raise SystemExit("STOPPED.json in %s: the orchestrator decides first" % out)
    before = current_mode(a.vdd_device)
    changed = before != (cw, ch)
    if changed:
        set_mode(a.vdd_device, cw, ch)
        time.sleep(3)
    print("virtual screen %s: %dx%d%s" % (a.vdd_device, cw, ch, " (was %dx%d)" % before if changed else ""), flush=True)
    if a.start_client:
        start_client(a.start_client, a.client_cdp)
    cl = drive.Driver(a.client_cdp)
    content = dv.Content(a.content_luid)
    try:
        if a.pair_dev:
            print("pairing:", dv.pair_dev(cl, a.host_url), flush=True)
        for rule, r, sw, sh, kbps in pts:
            if os.path.exists(os.path.join(dv.HERE, "PAUSE")):
                print("PAUSE flag: stopping", flush=True)
                return
            fails = incidents = 0
            while True:
                try:
                    one(cl, content, a, cw, ch, sw, sh, rule, kbps, out)
                    break
                except (dv.Foreign, dv.BadPicture) as e:
                    dv.wipe_run(os.path.join(out, tag_of(a, cw, ch, sw, sh, rule, kbps)), str(e))
                    content.stop()
                    cl.stop()
                    incidents += 1
                    dv.note_incident(out, e, kbps, incidents)
                    if incidents >= 3:
                        sys.exit(4)
                    time.sleep(60)
                except drive.PassFailed as e:
                    fails += 1
                    print("%s x%.3f attempt %d failed: %s" % (rule, r, fails, e), flush=True)
                    content.stop()
                    cl.stop()
                    if fails >= 2:
                        break
                    time.sleep(5)
    finally:
        content.stop()
        if a.start_client:
            stop_client()
        if changed:
            restore_mode(a.vdd_device)
            print("virtual screen %s: back to its own mode" % a.vdd_device, flush=True)


if __name__ == "__main__":
    main()
