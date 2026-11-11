"""Scores the Balanced preset bench (ratio.py): each recorded stream at S, upscaled back to
the client's size C — by MWSR, as the Enhancer does, and by plain bilinear, as a browser
does without it — against the page's own frame at C.

    py -E -X utf8 score_ratio.py runs\\R-1440 [--per-scene 8] [--jobs 3] [--threads 8] [--lpips]

For every run of the folder (one Auto bitrate rule, one ratio):
1. ffmpeg decodes the stream again (bit-exact) to RGB: BT.709 limited, chroma bilinear;
2. each frame's barcode — drawn at C, read with C's cells scaled — gives its scene and
   frame; per scene, --per-scene frames are kept: the last ones of a still (the settled
   picture), evenly spaced ones of a scroll;
3. each kept frame is upscaled to C: MWSR by Shader Upscaler's offline tool (the product's
   shader text on SwiftShader, MW_MWSR_TOOL), bilinear by Pillow; at 1:1 the frame is
   taken as it is — the Enhancer's pass sleeps there;
4. VMAF NEG with its motion feature forced to 0, PSNR-Y, SSIM and MS-SSIM against the
   reference at C, on the rows above C's barcode, both converted to 4:2:0 BT.709 limited
   the same way; LPIPS too with --lpips (MW_LPIPS_PY, as score.py).
Writes ratio-frames.csv and ratio-summary.json in each run, table.md in the folder. A file
named PAUSE next to the scripts stops it between two runs; a run already scored is kept.
"""
import argparse
import concurrent.futures as cf
import csv
import json
import os
import subprocess
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common as cm  # noqa: E402

CONTENT = os.path.join(cm.HERE, "content")
TOOL = os.environ.get("MW_MWSR_TOOL", r"E:\mwsweep\opt\mwsr-offline\mwsr_offline.py")
TOOL_PAUSE = os.environ.get("MW_MWSR_PAUSE", r"E:\mwsweep\opt\night\PAUSE")
METHODS = ("mwsr", "bilinear")


def decode_rgb(stream, w, h):
    """The stream again, as RGB frames: (index, HxWx3 uint8)."""
    fmt = {"hevc": "hevc", "h264": "h264", "obu": "obu"}[stream.rsplit(".", 1)[1]]
    vf = ("crop=%d:%d:0:0,scale=in_color_matrix=bt709:in_range=tv:out_range=pc"
          ":flags=bilinear+accurate_rnd+full_chroma_int,format=rgb24" % (w, h))
    p = subprocess.Popen([cm.FFMPEG, "-hide_banner", "-loglevel", "error", "-f", fmt, "-i", stream,
                          "-vf", vf, "-f", "rawvideo", "pipe:1"],
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, bufsize=0)
    size = w * h * 3
    i = 0
    try:
        while True:
            b = cm.read_exact(p.stdout, size)
            if b is None:
                break
            yield i, np.frombuffer(b, dtype=np.uint8).reshape(h, w, 3)
            i += 1
    finally:
        p.stdout.close()
        if p.wait() != 0:
            raise SystemExit("ffmpeg decode failed")


def luma(rgb):
    return rgb[:, :, 0] * 0.2126 + rgb[:, :, 1] * 0.7152 + rgb[:, :, 2] * 0.0722


def pick(found, scenes, per_scene):
    """found: {(sid, n): index}. Per scene: the last frames of a still, spread ones of a scroll."""
    keep = []
    for sid, s in scenes.items():
        ns = sorted(n for (k, n) in found if k == sid)
        if not ns:
            continue
        if s["mode"] == "still":
            chosen = ns[-per_scene:]
        else:
            idx = np.unique(np.linspace(0, len(ns) - 1, min(per_scene, len(ns))).round().astype(int))
            chosen = [ns[i] for i in idx]
        keep += [(sid, n, found[(sid, n)]) for n in chosen]
    return keep


def mwsr(src_png, cw, ch, out_png):
    if os.path.exists(out_png):
        return out_png
    if os.path.exists(TOOL_PAUSE):
        raise SystemExit("the MWSR tool is paused (%s)" % TOOL_PAUSE)
    r = subprocess.run([sys.executable, "-E", "-X", "utf8", TOOL, "run", src_png, "%dx%d" % (cw, ch), out_png],
                       capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(out_png):
        raise SystemExit("MWSR tool failed on %s: %s" % (src_png, (r.stderr or r.stdout)[-400:]))
    return out_png


def vmaf(work, dist, ref, w, rows, threads, tag):
    """libvmaf over two lists of RGB frames (rows x w), converted alike."""
    dp, rp = os.path.join(work, "dist-%s.rgb" % tag), os.path.join(work, "ref-%s.rgb" % tag)
    with open(dp, "wb") as f:
        for x in dist:
            f.write(np.ascontiguousarray(x).tobytes())
    with open(rp, "wb") as f:
        for x in ref:
            f.write(np.ascontiguousarray(x).tobytes())
    conv = "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p"
    lav = ("[0:v]%s[d];[1:v]%s[r];[d][r]libvmaf=n_threads=%d"
           ":model='version=vmaf_v0.6.1neg\\:name=negnm\\:motion.motion_force_zero=true'"
           ":feature=name=psnr|name=float_ssim|name=float_ms_ssim:log_fmt=json:log_path=vmaf-%s.json"
           % (conv, conv, threads, tag))
    vj = os.path.join(work, "vmaf-%s.json" % tag)
    if os.path.exists(vj):
        os.remove(vj)
    raw = ["-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % (w, rows), "-r", "60", "-i"]
    r = subprocess.run([cm.FFMPEG, "-hide_banner", "-nostats", "-loglevel", "error"] + raw + [dp] + raw + [rp]
                       + ["-lavfi", lav, "-f", "null", "-"], cwd=work, capture_output=True, text=True)
    os.remove(dp)
    os.remove(rp)
    if r.returncode != 0 or not os.path.exists(vj):
        raise SystemExit("libvmaf failed: %s" % r.stderr[-400:])
    frames = json.load(open(vj, encoding="utf-8"))["frames"]
    if len(frames) != len(dist):
        raise SystemExit("libvmaf scored %d frames of %d" % (len(frames), len(dist)))
    return [f["metrics"] for f in frames]


def lpips(pairs):
    sys.path.insert(0, os.path.join(cm.HERE, "..", "scaler-lab"))
    import cmp_lab  # noqa: E402
    py = os.environ.get("MW_LPIPS_PY")
    if not py:
        raise SystemExit("--lpips needs MW_LPIPS_PY (Shader's lpipsenv python)")
    out = []
    for rp, dp in pairs:
        r = subprocess.run([py, "-I", "-c", cmp_lab.LPIPS_SCRIPT, "8", rp, dp], capture_output=True, text=True)
        line = [x for x in r.stdout.splitlines() if x.startswith("{")]
        out.append(round(list(json.loads(line[-1]).values())[0], 6) if line else None)
    return out


def score_run(run, a):
    spec = json.load(open(os.path.join(run, "run.json"), encoding="utf-8"))
    w, h, cw, ch = spec["W"], spec["H"], spec["CW"], spec["CH"]
    rows = cm.crop_rows(ch)
    scenes = {s["id"]: s for s in spec["scenes"]}
    srcs = {sid: cm.load_rgb(os.path.join(CONTENT, s["src"])) for sid, s in scenes.items()}
    stream, codec = cm.annexb(run)
    work = os.path.join(run, "ratio-work")
    os.makedirs(work, exist_ok=True)

    found = {}
    counts = {"decoded": 0, "unreadable": 0, "grey": 0}
    for i, rgb in decode_rgb(stream, w, h):
        counts["decoded"] = i + 1
        v = cm.read_bar(luma(rgb), ch)
        if v is None:
            counts["unreadable"] += 1
            continue
        sid, n = cm.split(v)
        if sid not in scenes:
            counts["grey"] += 1
            continue
        found.setdefault((sid, n), i)
    keep = pick(found, scenes, a.per_scene)
    by_index = {i: (sid, n) for sid, n, i in keep}
    for i, rgb in decode_rgb(stream, w, h):
        if i in by_index:
            sid, n = by_index[i]
            p = os.path.join(work, "s-%d-%05d.png" % (sid, n))
            if not os.path.exists(p):
                Image.fromarray(rgb).save(p)

    same = (w, h) == (cw, ch)
    jobs = []
    with cf.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        for sid, n, _ in keep:
            s_png = os.path.join(work, "s-%d-%05d.png" % (sid, n))
            if not same:
                jobs.append(ex.submit(mwsr, s_png, cw, ch, os.path.join(work, "c-%d-%05d-mwsr.png" % (sid, n))))
        for j in jobs:
            j.result()

    rows_out = []
    per_method = {}
    for m in METHODS:
        dist, ref, pairs = [], [], []
        for sid, n, _ in keep:
            s_png = os.path.join(work, "s-%d-%05d.png" % (sid, n))
            if same:
                up = cm.load_rgb(s_png)
            elif m == "mwsr":
                up = cm.load_rgb(os.path.join(work, "c-%d-%05d-mwsr.png" % (sid, n)))
            else:
                up = np.asarray(Image.open(s_png).convert("RGB").resize((cw, ch), Image.BILINEAR))
            r_full = cm.ref(scenes[sid], srcs[sid], cw, ch, n)
            dist.append(up[:rows])
            ref.append(r_full[:rows])
            if a.lpips:
                rp = os.path.join(work, "r-%d-%05d.png" % (sid, n))
                dp = os.path.join(work, "d-%d-%05d-%s.png" % (sid, n, m))
                Image.fromarray(np.ascontiguousarray(r_full[:rows])).save(rp)
                Image.fromarray(np.ascontiguousarray(up[:rows])).save(dp)
                pairs.append((rp, dp))
        met = vmaf(work, dist, ref, cw, rows, a.threads, m)
        lp = lpips(pairs) if a.lpips else [None] * len(met)
        per_method[m] = []
        for (sid, n, _), x, l in zip(keep, met, lp):
            row = {"method": m, "scene": sid, "mode": scenes[sid]["mode"], "n": n,
                   "vmaf_negnm": round(x["negnm"], 4), "psnr_y": round(x["psnr_y"], 4),
                   "ssim": round(x["float_ssim"], 6), "ms_ssim": round(x["float_ms_ssim"], 6),
                   "lpips": "" if l is None else l}
            rows_out.append(row)
            per_method[m].append(row)

    with open(os.path.join(run, "ratio-frames.csv"), "w", newline="", encoding="utf-8") as f:
        wr = csv.DictWriter(f, fieldnames=list(rows_out[0].keys()))
        wr.writeheader()
        wr.writerows(rows_out)
    summ = {"rule": spec["rule"], "ratio": spec["ratio"], "S": [w, h], "C": [cw, ch], "kbps": spec["kbps"],
            "codec": codec, "counts": counts, "kept": len(keep), "methods": {}}
    for m, rs in per_method.items():
        d = {}
        for key, sel in (("all", rs), ("still", [r for r in rs if r["mode"] == "still"]),
                         ("scroll", [r for r in rs if r["mode"] == "scroll"])):
            if not sel:
                continue
            d[key] = {k: float(np.mean([r[k] for r in sel])) for k in ("vmaf_negnm", "psnr_y", "ssim", "ms_ssim")}
            lps = [r["lpips"] for r in sel if r["lpips"] != ""]
            if lps:
                d[key]["lpips"] = float(np.mean(lps))
            d[key]["frames"] = len(sel)
        summ["methods"][m] = d
    json.dump(summ, open(os.path.join(run, "ratio-summary.json"), "w", encoding="utf-8"), indent=1)
    return summ


def table(out_dir, summaries):
    lines = ["| Rule | Ratio | Stream | Mbit/s | MWSR VMAF NEG | still | scroll | PSNR-Y | MS-SSIM | LPIPS "
             "| Bilinear VMAF NEG | PSNR-Y |",
             "|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for s in sorted(summaries, key=lambda s: (s["rule"], s["ratio"])):
        mw, bl = s["methods"].get("mwsr", {}), s["methods"].get("bilinear", {})
        g = lambda d, part, k, f="%.2f": (f % d[part][k]) if part in d and k in d[part] else "–"  # noqa: E731
        lines.append("| %s | ×%.3f | %dx%d | %d | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            s["rule"], s["ratio"], s["S"][0], s["S"][1], s["kbps"] // 1000,
            g(mw, "all", "vmaf_negnm"), g(mw, "still", "vmaf_negnm"), g(mw, "scroll", "vmaf_negnm"),
            g(mw, "all", "psnr_y"), g(mw, "all", "ms_ssim", "%.4f"), g(mw, "all", "lpips", "%.4f"),
            g(bl, "all", "vmaf_negnm"), g(bl, "all", "psnr_y")))
    open(os.path.join(out_dir, "table.md"), "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print("\n".join(lines))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--per-scene", type=int, default=8)
    ap.add_argument("--jobs", type=int, default=3, help="MWSR tool calls at once (they share the CPU)")
    ap.add_argument("--threads", type=int, default=8)
    ap.add_argument("--lpips", action="store_true")
    ap.add_argument("--rescore", action="store_true", help="score runs that have a summary already")
    a = ap.parse_args()
    folder = os.path.abspath(a.folder)
    summaries = []
    for name in sorted(os.listdir(folder)):
        run = os.path.join(folder, name)
        if not os.path.exists(os.path.join(run, "run.json")):
            continue
        summary = os.path.join(run, "ratio-summary.json")
        if os.path.exists(summary) and not a.rescore:
            summaries.append(json.load(open(summary, encoding="utf-8")))
            continue
        if os.path.exists(os.path.join(cm.HERE, "PAUSE")):
            print("PAUSE flag: stopping", flush=True)
            break
        print("scoring", name, flush=True)
        summaries.append(score_run(run, a))
    if summaries:
        table(folder, summaries)


if __name__ == "__main__":
    main()
