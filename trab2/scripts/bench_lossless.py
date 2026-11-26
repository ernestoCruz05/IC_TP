#!/usr/bin/env python3
"""Compare img_lossless with JPEG-LS, JPEG-XL, PNG, zstd, xz, bzip2, and gzip."""

import argparse
import filecmp
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

RAW_NAME_RE = re.compile(r"u(8|16)(be|le)-\d+x(\d+)x(\d+)\.raw$", re.IGNORECASE)


class ToolError(Exception):
    pass


def available(program):
    return (Path(program).is_file() if "/" in program else shutil.which(program)) is not None


def parse_pnm_info(path):
    with open(path, "rb") as f:
        tokens = []
        while len(tokens) < 4:
            ch = f.read(1)
            if not ch:
                raise ValueError(f"truncated PNM header: {path}")
            if ch in b" \t\r\n":
                continue
            if ch == b"#":
                while ch and ch not in b"\r\n":
                    ch = f.read(1)
                continue
            buf = [ch]
            while True:
                ch = f.read(1)
                if not ch or ch in b" \t\r\n#":
                    if ch == b"#":
                        while ch and ch not in b"\r\n":
                            ch = f.read(1)
                    break
                buf.append(ch)
            tokens.append(b"".join(buf).decode("ascii"))
        header_len = f.tell()
    magic = tokens[0]
    if magic not in ("P5", "P6"):
        raise ValueError(f"unsupported PNM magic '{magic}': {path}")
    cols, rows, maxval = int(tokens[1]), int(tokens[2]), int(tokens[3])
    bpp = 16 if maxval > 255 else 8
    return {
        "path": path,
        "kind": "ppm" if magic == "P6" else "pgm",
        "rows": rows,
        "cols": cols,
        "channels": 3 if magic == "P6" else 1,
        "bpp": bpp,
        "big_endian": True,
        "maxval": maxval,
        "header_len": header_len,
        "pixels": rows * cols,
        "size": path.stat().st_size,
    }


def parse_image_info(path, raw_rows, raw_cols, raw_bpp, raw_endian):
    suffix = path.suffix.lower()
    if suffix in (".pgm", ".ppm"):
        return parse_pnm_info(path)
    if suffix == ".raw":
        m = RAW_NAME_RE.search(path.name)
        if m:
            bpp = int(m.group(1))
            be = m.group(2).lower() == "be"
            rows = int(m.group(3))
            cols = int(m.group(4))
        elif raw_rows and raw_cols:
            bpp = raw_bpp or 8
            be = (raw_endian == "be")
            rows, cols = raw_rows, raw_cols
        else:
            raise ValueError(
                f"cannot infer RAW geometry from '{path.name}'; "
                "pass -rows, -cols, -bpp, and -be/-le"
            )
        return {
            "path": path,
            "kind": "raw",
            "rows": rows,
            "cols": cols,
            "channels": 1,
            "bpp": bpp,
            "big_endian": be,
            "maxval": 65535 if bpp == 16 else 255,
            "header_len": 0,
            "pixels": rows * cols,
            "size": path.stat().st_size,
        }
    raise ValueError(f"unsupported image extension: {path}")


def raw_pixel_bytes(info, path):
    data = path.read_bytes()
    if info["kind"] == "raw":
        return data
    pnm = parse_pnm_info(path)
    return data[pnm["header_len"]:]


GNU_TIME = shutil.which("time")


def run_timed(cmd, stdout_path, rss_file):
    wrapped = [GNU_TIME, "-f", "%M", "-o", str(rss_file), *cmd] if GNU_TIME else cmd
    sink_path = stdout_path if stdout_path is not None else os.devnull
    with open(sink_path, "wb") as sink:
        t0 = time.perf_counter()
        proc = subprocess.run(wrapped, stdin=subprocess.DEVNULL,
                              stdout=sink, stderr=subprocess.PIPE)
        elapsed = time.perf_counter() - t0
    if proc.returncode != 0:
        msg = proc.stderr.decode(errors="replace").strip()
        raise ToolError(f"{cmd[0]} exited {proc.returncode}: {msg}")
    if not GNU_TIME:
        return elapsed, None
    return elapsed, int(rss_file.read_text().split()[-1])


def ffmpeg_pix_fmt(info):
    if info["kind"] == "ppm":
        return "rgb48be" if info["bpp"] == 16 else "rgb24"
    if info["bpp"] == 16:
        return "gray16be" if info["big_endian"] else "gray16le"
    return "gray"


def build_candidates(enc, dec, include_no_rct):
    def our_enc(extra):
        def fn(info, out):
            cmd = [enc, *extra]
            if info["kind"] == "raw":
                cmd += ["-rows", str(info["rows"]), "-cols", str(info["cols"])]
                if info["bpp"] == 16:
                    cmd += ["-bpp", "16", "-be" if info["big_endian"] else "-le"]
            cmd += [str(info["path"]), str(out)]
            return cmd, None, "file"
        return fn

    def our_dec(info, inp, out):
        return [dec, str(inp), str(out)], None

    def ff_enc(codec, ext):
        def fn(info, out):
            target = out.with_suffix(ext)
            cmd = ["ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-y"]
            if info["kind"] == "raw":
                cmd += ["-f", "rawvideo", "-pix_fmt", ffmpeg_pix_fmt(info),
                        "-s", f"{info['cols']}x{info['rows']}"]
            cmd += ["-i", str(info["path"]), "-threads", "1", "-c:v", codec, str(target)]
            return cmd, None, "pixels"
        return fn

    def ff_dec(info, inp, out):
        cmd = ["ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
               "-y", "-threads", "1", "-i", str(inp)]
        if info["kind"] == "raw":
            cmd += ["-f", "rawvideo", "-pix_fmt", ffmpeg_pix_fmt(info), str(out)]
        else:
            cmd += ["-f", "image2", "-c:v", "ppm" if info["kind"] == "ppm" else "pgm",
                    str(out)]
        return cmd, None

    def cjxl_enc(info, out):
        if info["kind"] == "raw":
            raise ToolError("cjxl does not accept raw files directly")
        target = out.with_suffix(".jxl")
        return ["cjxl", "--quiet", "-d", "0", "-e", "7", "--num_threads=1",
                str(info["path"]), str(target)], None, "pixels"

    def djxl_dec(info, inp, out):
        ext = ".ppm" if info["kind"] == "ppm" else ".pgm"
        return ["djxl", "--quiet", "--num_threads=1", str(inp),
                str(out.with_suffix(ext))], None

    def piped_enc(*base):
        return lambda info, out: ([*base, str(info["path"])], out, "file")

    def piped_dec(*base):
        return lambda info, inp, out: ([*base, str(inp)], out)

    candidates = [
        ("img_lossless", [enc, dec], our_enc([]), our_dec, ".il"),
    ]
    if include_no_rct:
        candidates.append(
            ("img_lossless -no-rct", [enc, dec], our_enc(["-no-rct"]), our_dec, ".il")
        )
    candidates.extend([
        ("JPEG-LS (ffmpeg)", ["ffmpeg"], ff_enc("jpegls", ".jls"), ff_dec, ".jls"),
        ("JPEG-XL (cjxl -d 0)", ["cjxl", "djxl"], cjxl_enc, djxl_dec, ".jxl"),
        ("PNG (ffmpeg)", ["ffmpeg"], ff_enc("png", ".png"), ff_dec, ".png"),
        ("xz -6 -T1", ["xz"], piped_enc("xz", "-6", "-T1", "-c"),
         piped_dec("xz", "-d", "-T1", "-c"), ".xz"),
        ("xz -9 -T1", ["xz"], piped_enc("xz", "-9", "-T1", "-c"),
         piped_dec("xz", "-d", "-T1", "-c"), ".xz"),
        ("zstd -3 -T1", ["zstd"], piped_enc("zstd", "-3", "-T1", "-q", "-c"),
         piped_dec("zstd", "-d", "-q", "-c"), ".zst"),
        ("zstd -19 -T1", ["zstd"], piped_enc("zstd", "-19", "-T1", "-q", "-c"),
         piped_dec("zstd", "-d", "-q", "-c"), ".zst"),
        ("bzip2 -9", ["bzip2"], piped_enc("bzip2", "-9", "-c"),
         piped_dec("bzip2", "-d", "-c"), ".bz2"),
        ("gzip -9", ["gzip"], piped_enc("gzip", "-9", "-c"),
         piped_dec("gzip", "-d", "-c"), ".gz"),
    ])

    found = []
    for name, reqs, enc_fn, dec_fn, ext in candidates:
        missing = [r for r in reqs if not available(r)]
        if missing:
            print(f"skipping {name}: {', '.join(missing)} not found", file=sys.stderr)
        else:
            found.append((name, enc_fn, dec_fn, ext))
    return found


def max_opt(a, b):
    return b if a is None else (a if b is None else max(a, b))


def fmt_mib(kb):
    return "n/a" if kb is None else f"{kb / 1024.0:.1f}"


def measure_tool(name, enc_fn, dec_fn, ext, images, work, runs):
    res = {
        "name": name,
        "size": 0,
        "encode": 0.0,
        "decode": 0.0,
        "encode_rss": None,
        "decode_rss": None,
        "exact": True,
        "error": None,
        "per_file": {},
    }
    rss_file = work / "rss.txt"
    for info in images:
        packed_base = work / "packed"
        packed = packed_base.with_suffix(ext)
        restored = work / ("restored" + info["path"].suffix)
        best_enc = float("inf")
        best_dec = float("inf")
        file_enc_rss = None
        file_dec_rss = None
        try:
            for _ in range(runs):
                if packed.exists():
                    packed.unlink()
                if restored.exists():
                    restored.unlink()
                enc_cmd, enc_out, cmp_mode = enc_fn(info, packed)
                t_enc, r_enc = run_timed(enc_cmd, enc_out, rss_file)
                best_enc = min(best_enc, t_enc)
                res["encode_rss"] = max_opt(res["encode_rss"], r_enc)
                file_enc_rss = max_opt(file_enc_rss, r_enc)

                dec_cmd, dec_out = dec_fn(info, packed, restored)
                t_dec, r_dec = run_timed(dec_cmd, dec_out, rss_file)
                best_dec = min(best_dec, t_dec)
                res["decode_rss"] = max_opt(res["decode_rss"], r_dec)
                file_dec_rss = max_opt(file_dec_rss, r_dec)

                if cmp_mode == "file":
                    filecmp.clear_cache()
                    if not filecmp.cmp(info["path"], restored, shallow=False):
                        res["exact"] = False
                        raise ToolError("round trip file differs")
                else:
                    if raw_pixel_bytes(info, info["path"]) != raw_pixel_bytes(info, restored):
                        res["exact"] = False
                        raise ToolError("round trip pixels differ")
            sz = packed.stat().st_size
            res["size"] += sz
        except (ToolError, OSError, ValueError) as exc:
            res["error"] = f"skipped/failed on {info['path'].name} ({exc})"
            return res

        res["encode"] += best_enc
        res["decode"] += best_dec
        res["per_file"][info["path"].name] = {
            "size": sz,
            "original": info["size"],
            "pixels": info["pixels"],
            "encode": best_enc,
            "decode": best_dec,
            "encode_rss": file_enc_rss,
            "decode_rss": file_dec_rss,
        }
    return res


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--enc", default="build-rel/src/img_lossless_enc")
    parser.add_argument("--dec", default="build-rel/src/img_lossless_dec")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--no-rct", action="store_true",
                        help="also benchmark img_lossless -no-rct")
    parser.add_argument("-rows", dest="raw_rows", type=int, default=0)
    parser.add_argument("-cols", dest="raw_cols", type=int, default=0)
    parser.add_argument("-bpp", dest="raw_bpp", type=int, default=8)
    parser.add_argument("-be", action="store_const", const="be", dest="raw_endian")
    parser.add_argument("-le", action="store_const", const="le", dest="raw_endian")
    parser.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()

    if args.runs < 1:
        parser.error("--runs must be >= 1")
    for binary in (args.enc, args.dec):
        if not available(binary):
            parser.error(f"executable not found: {binary}")

    images = []
    for p in args.files:
        rp = p.resolve()
        if not rp.is_file():
            parser.error(f"file not found: {p}")
        images.append(parse_image_info(rp, args.raw_rows, args.raw_cols,
                                       args.raw_bpp, args.raw_endian))

    total_orig = sum(im["size"] for im in images)
    total_pixels = sum(im["pixels"] for im in images)

    print(f"{platform.platform()}; Python {platform.python_version()}")
    cpu = platform.processor()
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.is_file():
        cpu = next((line.split(":", 1)[1].strip()
                    for line in cpuinfo.read_text().splitlines()
                    if line.startswith("model name")), cpu)
    print(f"{cpu}; {os.cpu_count()} logical CPUs")
    print(f"{len(images)} image(s), {total_orig} original bytes, {total_pixels} total pixels.\n")

    candidates = build_candidates(args.enc, args.dec, args.no_rct)
    results = []
    with tempfile.TemporaryDirectory(prefix="bench-img-") as tmp:
        work = Path(tmp)
        for name, enc_fn, dec_fn, ext in candidates:
            print(f"Running {name}...", file=sys.stderr)
            results.append(measure_tool(name, enc_fn, dec_fn, ext, images, work, args.runs))

    ok_res = [r for r in results if not r["error"]]
    bad_res = [r for r in results if r["error"]]

    print(f"Best of {args.runs} run(s) per image. RSS is peak GNU time memory (MiB).\n")
    print("| Tool | Size (bytes) | Ratio | Avg bpp | Encode (s) | Decode (s) | Encode RSS (MiB) | Decode RSS (MiB) | Round trip |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---|")
    for r in ok_res:
        bpp = (r["size"] * 8.0) / total_pixels
        ratio = 100.0 * r["size"] / total_orig
        print(f"| {r['name']} | {r['size']} | {ratio:.2f}% | {bpp:.3f} | "
              f"{r['encode']:.3f} | {r['decode']:.3f} | "
              f"{fmt_mib(r['encode_rss'])} | {fmt_mib(r['decode_rss'])} | "
              f"{'exact' if r['exact'] else 'differs'} |")

    if len(images) > 1:
        print("\nPer-image results (bpp = compressed_bytes * 8 / pixels):")
        for im in images:
            name = im["path"].name
            print(f"\n### {name} ({im['cols']}x{im['rows']}, {im['size']} bytes)")
            print("| Tool | Size (bytes) | Ratio | bpp | Encode (s) | Decode (s) | Enc RSS (MiB) | Dec RSS (MiB) |")
            print("|---|---:|---:|---:|---:|---:|---:|---:|")
            for r in ok_res:
                item = r["per_file"].get(name)
                if not item:
                    continue
                bpp = (item["size"] * 8.0) / item["pixels"]
                ratio = 100.0 * item["size"] / item["original"]
                print(f"| {r['name']} | {item['size']} | {ratio:.2f}% | {bpp:.3f} | "
                      f"{item['encode']:.3f} | {item['decode']:.3f} | "
                      f"{fmt_mib(item['encode_rss'])} | {fmt_mib(item['decode_rss'])} |")

    for r in bad_res:
        print(f"\nNote — {r['name']}: {r['error']}", file=sys.stderr)

    return 0


if __name__ == "__main__":
    sys.exit(main())
