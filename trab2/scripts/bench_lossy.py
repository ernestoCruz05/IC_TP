#!/usr/bin/env python3
"""Rate-distortion benchmark of img_lossy against JPEG, JPEG 2000 and JPEG-XL."""

import argparse
import csv
import math
import os
import platform
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

from bench_lossless import ToolError, available, fmt_mib, max_opt, parse_pnm_info, run_timed

OUR_Q = [1, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100]
JPEG_Q = [5, 10, 20, 30, 50, 70, 80, 90, 95, 100]
J2K_RATIO = [128, 64, 32, 16, 10, 8, 6, 4, 3, 2, 1.5]
JXL_Q = [10, 20, 30, 50, 70, 80, 90, 95, 98]
VARIANTS = [
    ("img_lossy -transform dct", ["-transform", "dct"]),
    ("img_lossy -transform haar", ["-transform", "haar"]),
    ("img_lossy -levels 1", ["-levels", "1"]),
    ("img_lossy -levels 3", ["-levels", "3"]),
]
COLORS = ["#257de0", "#f47230", "#00b894", "#f2a600", "#ee7fac"]
MARKERS = ["o", "s", "^", "D", "v"]


def read_pixels(path):
    info = parse_pnm_info(path)
    count = info["pixels"] * info["channels"]
    data = path.read_bytes()[info["header_len"]:]
    if info["maxval"] != 255 or len(data) < count:
        raise ToolError(f"{path.name} is not an 8-bit image with {count} samples")
    return info, np.frombuffer(data, dtype=np.uint8, count=count).astype(np.int64)


def psnr(se, samples):
    return math.inf if se == 0 else 10.0 * math.log10(255.0 * 255.0 * samples / se)


def build_codecs(enc, dec, variants, kind):
    def ours(extra):
        return lambda info, q, out: [enc, *extra, "-q", str(q), str(info["path"]), str(out)]

    def ours_dec(info, inp, out):
        return [dec, str(inp), str(out)]

    codecs = [("img_lossy", "q", [enc, dec], OUR_Q, ours([]), ours_dec, ".ily")]
    if variants:
        codecs += [(name, "q", [enc, dec], OUR_Q, ours(extra), ours_dec, ".ily")
                   for name, extra in VARIANTS]
    codecs += [
        ("JPEG (cjpeg -optimize)", "q", ["cjpeg", "djpeg"], JPEG_Q,
         lambda info, q, out: ["cjpeg", "-optimize", "-quality", str(q),
                               "-outfile", str(out), str(info["path"])],
         lambda info, inp, out: ["djpeg", "-pnm", "-outfile", str(out), str(inp)],
         ".jpg"),
        ("JPEG 2000 (opj_compress -I)", "r", ["opj_compress", "opj_decompress"], J2K_RATIO,
         lambda info, r, out: ["opj_compress", "-i", str(info["path"]), "-o", str(out),
                               "-I", "-r", str(r), "-threads", "1"],
         lambda info, inp, out: ["opj_decompress", "-i", str(inp), "-o", str(out),
                                 "-threads", "1"],
         ".j2k"),
        ("JPEG-XL (cjxl -e 7)", "q", ["cjxl", "djxl"], JXL_Q,
         lambda info, q, out: ["cjxl", "--quiet", "-q", str(q), "-e", "7",
                               "--num_threads=1", str(info["path"]), str(out)],
         lambda info, inp, out: ["djxl", "--quiet", "--num_threads=1", str(inp), str(out)],
         ".jxl"),
    ]
    if kind == "ppm":
        codecs.append(
            ("JPEG 4:4:4 (cjpeg -optimize -sample 1x1)", "q", ["cjpeg", "djpeg"], JPEG_Q,
             lambda info, q, out: ["cjpeg", "-optimize", "-sample", "1x1", "-quality", str(q),
                                   "-outfile", str(out), str(info["path"])],
             lambda info, inp, out: ["djpeg", "-pnm", "-outfile", str(out), str(inp)],
             ".jpg"))
    found = []
    for name, pname, reqs, params, enc_fn, dec_fn, ext in codecs:
        missing = [r for r in reqs if not available(r)]
        if missing:
            print(f"skipping {name}: {', '.join(missing)} not found", file=sys.stderr)
        else:
            found.append({"name": name, "pname": pname, "params": params,
                          "enc": enc_fn, "dec": dec_fn, "ext": ext})
    return found


def measure(codec, images, work, runs):
    rss_file = work / "rss.txt"
    packed = work / ("packed" + codec["ext"])
    points = []
    for param in codec["params"]:
        point = {"setting": f"{codec['pname']}={param}", "bytes": 0, "pixels": 0,
                 "se": 0, "samples": 0, "encode": 0.0, "decode": 0.0,
                 "encode_rss": None, "decode_rss": None, "per_image": []}
        for info, original in images:
            restored = work / ("restored" + info["path"].suffix)
            best_enc = best_dec = math.inf
            enc_rss = dec_rss = None
            for _ in range(runs):
                packed.unlink(missing_ok=True)
                restored.unlink(missing_ok=True)
                t, r = run_timed(codec["enc"](info, param, packed), None, rss_file)
                best_enc, enc_rss = min(best_enc, t), max_opt(enc_rss, r)
                t, r = run_timed(codec["dec"](info, packed, restored), None, rss_file)
                best_dec, dec_rss = min(best_dec, t), max_opt(dec_rss, r)
            dinfo, decoded = read_pixels(restored)
            if (dinfo["rows"], dinfo["cols"], dinfo["channels"]) != \
                    (info["rows"], info["cols"], info["channels"]):
                raise ToolError(f"decoded {info['path'].name} has different dimensions")
            diff = decoded - original
            se = int(np.dot(diff, diff))
            size = packed.stat().st_size
            point["bytes"] += size
            point["pixels"] += info["pixels"]
            point["se"] += se
            point["samples"] += diff.size
            point["encode"] += best_enc
            point["decode"] += best_dec
            point["encode_rss"] = max_opt(point["encode_rss"], enc_rss)
            point["decode_rss"] = max_opt(point["decode_rss"], dec_rss)
            point["per_image"].append({
                "image": info["path"].name, "bytes": size, "pixels": info["pixels"],
                "bpp": size * 8.0 / info["pixels"], "psnr": psnr(se, diff.size),
                "encode": best_enc, "decode": best_dec,
                "encode_rss": enc_rss, "decode_rss": dec_rss,
            })
        point["bpp"] = point["bytes"] * 8.0 / point["pixels"]
        point["psnr"] = psnr(point["se"], point["samples"])
        points.append(point)
    return points


def bpp_at(points, target):
    pts = sorted((p["bpp"], p["psnr"]) for p in points)
    for (b0, p0), (b1, p1) in zip(pts, pts[1:]):
        if p0 <= target <= p1 and p1 > p0:
            return b0 + (b1 - b0) * (target - p0) / (p1 - p0)
    return None


def plot(results, names, path, title):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, ax = plt.subplots(figsize=(7.0, 4.5), dpi=150)
    for i, name in enumerate(names):
        pts = sorted((p["bpp"], p["psnr"]) for p in results[name])
        ax.plot([b for b, _ in pts], [s for _, s in pts], color=COLORS[i],
                marker=MARKERS[i], markersize=5, markeredgecolor="#ffffff",
                markeredgewidth=1.0, linewidth=1.5, solid_joinstyle="round",
                solid_capstyle="round", label=name)
    ax.set_xlabel("Taxa (bpp)", color="#191919")
    ax.set_ylabel("PSNR (dB)", color="#191919")
    ax.set_title(title, color="#191919", loc="left")
    ax.grid(True, color="#e5e5e5", linewidth=0.6, linestyle="-")
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color("#999999")
    ax.tick_params(colors="#666666")
    ax.legend(loc="best", framealpha=0.9, edgecolor="#e5e5e5", labelcolor="#191919")
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--enc", default="build-rel/src/img_lossy_enc")
    parser.add_argument("--dec", default="build-rel/src/img_lossy_dec")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--variants", action="store_true",
                        help="also sweep -transform dct/haar and -levels 1/3")
    parser.add_argument("--targets", default="35,40,45,50",
                        help="PSNR values (dB) for the matched-quality table")
    parser.add_argument("--csv", type=Path, help="write per-image results here")
    parser.add_argument("--plot", type=Path,
                        help="write the R-D curve PNG here (and <name>-variants.png)")
    parser.add_argument("--title", default="")
    parser.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()

    if args.runs < 1:
        parser.error("--runs must be >= 1")
    for binary in (args.enc, args.dec):
        if not available(binary):
            parser.error(f"executable not found: {binary}")
    targets = [float(t) for t in args.targets.split(",")]

    images = []
    for p in args.files:
        rp = p.resolve()
        if not rp.is_file() or rp.suffix.lower() not in (".pgm", ".ppm"):
            parser.error(f"not a PGM/PPM file: {p}")
        try:
            images.append(read_pixels(rp))
        except (ToolError, ValueError) as exc:
            parser.error(str(exc))
    kinds = {info["kind"] for info, _ in images}
    if len(kinds) != 1:
        parser.error("give either PGM or PPM files, not both: bpp is per pixel")
    kind = kinds.pop()
    total_pixels = sum(info["pixels"] for info, _ in images)

    print(f"{platform.platform()}; Python {platform.python_version()}")
    cpuinfo = Path("/proc/cpuinfo")
    cpu = platform.processor()
    if cpuinfo.is_file():
        cpu = next((line.split(":", 1)[1].strip()
                    for line in cpuinfo.read_text().splitlines()
                    if line.startswith("model name")), cpu)
    print(f"{cpu}; {os.cpu_count()} logical CPUs")
    for cmd in (["cjpeg", "-version"], ["opj_compress", "-h"], ["cjxl", "--version"]):
        if available(cmd[0]):
            out = subprocess.run(cmd, capture_output=True, text=True)
            m = re.search(r"(\d+\.\d+\.\d+)", out.stdout + out.stderr)
            print(f"{cmd[0]} {m.group(1) if m else 'unknown version'}")
    print(f"{len(images)} {kind.upper()} image(s), {total_pixels} pixels, "
          f"uncompressed {8 * images[0][0]['channels']} bpp.")
    print(f"Best of {args.runs} run(s) per image, one thread. bpp = bytes * 8 / pixels. "
          "PSNR is aggregate: total squared error over all samples of all images.\n")

    codecs = build_codecs(args.enc, args.dec, args.variants, kind)
    results = {}
    with tempfile.TemporaryDirectory(prefix="bench-lossy-") as tmp:
        for codec in codecs:
            print(f"Running {codec['name']}...", file=sys.stderr)
            try:
                results[codec["name"]] = measure(codec, images, Path(tmp), args.runs)
            except (ToolError, OSError, ValueError) as exc:
                print(f"Note: {codec['name']} failed ({exc})", file=sys.stderr)

    for name, points in results.items():
        print(f"### {name}")
        print("| Setting | Bytes | bpp | PSNR (dB) | Encode (s) | Decode (s) "
              "| Enc RSS (MiB) | Dec RSS (MiB) |")
        print("|---|---:|---:|---:|---:|---:|---:|---:|")
        for p in points:
            print(f"| {p['setting']} | {p['bytes']} | {p['bpp']:.3f} | {p['psnr']:.2f} | "
                  f"{p['encode']:.3f} | {p['decode']:.3f} | "
                  f"{fmt_mib(p['encode_rss'])} | {fmt_mib(p['decode_rss'])} |")
        print()

    ref = results.get("img_lossy")
    print("### bpp needed for a given PSNR")
    print("Linear interpolation between the two nearest measured points; "
          "n/a when the PSNR is outside the codec's range. "
          "Percentages are relative to img_lossy.\n")
    print("| Codec | " + " | ".join(f"{t:g} dB" for t in targets) + " |")
    print("|---|" + "---:|" * len(targets))
    for name, points in results.items():
        cells = []
        for t in targets:
            b = bpp_at(points, t)
            r = bpp_at(ref, t) if ref else None
            if b is None:
                cells.append("n/a")
            elif r and name != "img_lossy":
                cells.append(f"{b:.3f} ({100.0 * (b / r - 1.0):+.1f}%)")
            else:
                cells.append(f"{b:.3f}")
        print(f"| {name} | " + " | ".join(cells) + " |")

    if args.csv:
        with open(args.csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["codec", "setting", "image", "bytes", "pixels", "bpp", "psnr_db",
                        "encode_s", "decode_s", "encode_rss_kib", "decode_rss_kib"])
            for name, points in results.items():
                for p in points:
                    for im in p["per_image"]:
                        w.writerow([name, p["setting"], im["image"], im["bytes"],
                                    im["pixels"], f"{im['bpp']:.4f}", f"{im['psnr']:.4f}",
                                    f"{im['encode']:.4f}", f"{im['decode']:.4f}",
                                    im["encode_rss"], im["decode_rss"]])

    if args.plot:
        title = args.title or f"{len(images)} imagens {kind.upper()}"
        others = [n for n in results if not n.startswith("img_lossy")]
        plot(results, [n for n in ["img_lossy", *others] if n in results], args.plot, title)
        variant_names = [n for n in results if n.startswith("img_lossy")]
        if len(variant_names) > 1:
            plot(results, variant_names,
                 args.plot.with_name(args.plot.stem + "-variants" + args.plot.suffix),
                 title + ": variantes do img_lossy")

    return 0


if __name__ == "__main__":
    sys.exit(main())
