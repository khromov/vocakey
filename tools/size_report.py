#!/usr/bin/env python3
"""CI's firmware size report: the shipping image and its static RAM against the ceilings in tools/size_budget.json.

  python tools/size_report.py BUILD_DIR [--budget FILE] [--size-json FILE] [--summary FILE] [--comment FILE] [--sha S]
                               [--figures-out FILE] [--base FILE --base-sha S --base-name B]
  python tools/size_report.py --from-figures FILE [--base FILE --base-sha S --base-name B] [...]

Report-only. A figure over its ceiling is reported (OK / over budget, with the delta), never an error: the exit status
is 0 either way. It is 1 only when the report itself could not be made, and then --summary and --comment carry a
notice saying so instead of the table, so a stale table is never left standing.

The figures come from BUILD_DIR: the image's size (the app .bin), the memory types of `esp_idf_size --format json2`
on the link map (DIRAM .text/.data/.bss, IRAM, External RAM .bss), and `_heap_start` read from the ELF's symbol table
(where the internal heap begins: everything static in internal RAM sits below it). Beside each, what it can at most
be (Max) and how much of that it uses: the smallest app partition in partitions.csv for the image, the size tool's
totals for DIRAM and IRAM, and for PSRAM the size in the budget file's "capacities" (the chip's 8 MB, which the build
only detects at boot). The three DIRAM parts share DIRAM, and `_heap_start` is an address: no Max of their own. What
is free at run time (the heaps) is not in a static report: test/device/perf_run.py measures it on the board. esp_idf_size ships with ESP-IDF:
CI runs this with IDF's Python, after export.sh. On the host, hand it that tool's JSON instead:

  tools/idf.sh size --format json2 --output-file build/size.json
  python3 tools/size_report.py build --size-json build/size.json

The table goes to stdout as Markdown. --summary appends it to a file ($GITHUB_STEP_SUMMARY); --comment writes the
pull request comment's body, which starts with the marker CI finds the comment by, so each push edits that one comment.

Against main: --figures-out writes what was measured (the figures and their Max) as JSON, and --from-figures reads
such a file in place of a build directory. --base names such a file measured on main's build (CI: the commit the pull
request's own build was merged with, built and measured the same way), and the table gains a "vs main" column, each
figure minus main's (--base-name: the branch, when it is not main). A --base that cannot be read (main's build
failed) leaves the column there, saying so, rather than dropping it unseen.
"""
import argparse
import json
import struct
import subprocess
import sys
import traceback
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MARKER = "<!-- vocakey-size-report -->"

# key, label (the ceilings file uses the keys)
FIGURES = [
    ("image", "Image (app .bin)"),
    ("diram", "Internal RAM, static: DIRAM used"),
    ("diram_text", "DIRAM .text (IRAM code)"),
    ("diram_data", "DIRAM .data"),
    ("diram_bss", "DIRAM .bss"),
    ("heap_start", "`_heap_start`"),
    ("iram", "IRAM .text + .vectors (SRAM0)"),
    ("psram_bss", "PSRAM .bss"),
]
ADDRESSES = {"heap_start"}


def elf_symbol(path, name):
    """A symbol's value from a 32-bit little-endian ELF's .symtab, without the toolchain's nm."""
    data = Path(path).read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError(f"{path}: not a 32-bit little-endian ELF")
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    sections = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
    want = name.encode()
    for sh in sections:
        if sh[1] != 2:  # SHT_SYMTAB
            continue
        offset, size, link, entsize = sh[4], sh[5], sh[6], sh[9]
        strtab = sections[link][4]
        for p in range(offset, offset + size, entsize):
            st_name, st_value = struct.unpack_from("<II", data, p)
            start = strtab + st_name
            if data[start:start + len(want) + 1] == want + b"\0":
                return st_value
    raise KeyError(f"{path}: no symbol {name}")


def app_partition_max(path):
    """The smallest app partition in a partition table CSV: every OTA slot has to hold the image."""
    units = {"K": 1024, "M": 1024 * 1024}
    sizes = []
    for line in Path(path).read_text().splitlines():
        cols = [c.strip() for c in line.split("#", 1)[0].split(",")]
        if len(cols) >= 5 and cols[1] == "app" and cols[4]:
            s = cols[4]
            sizes.append(int(s[:-1], 0) * units[s[-1].upper()] if s[-1].upper() in units else int(s, 0))
    if not sizes:
        raise ValueError(f"{path}: no app partition")
    return min(sizes)


def size_json(map_path):
    out = subprocess.run([sys.executable, "-m", "esp_idf_size", "--format", "json2", str(map_path)],
                         check=True, capture_output=True, text=True).stdout
    return json.loads(out)


def gather(build, size):
    desc = json.loads((build / "project_description.json").read_text())
    layout = {m["name"]: m for m in size["layout"]}

    def part(mem, sec):
        return layout[mem]["parts"].get(sec, {}).get("size", 0)

    figures = {
        "image": (build / desc["app_bin"]).stat().st_size,
        "diram": layout["DIRAM"]["used"],
        "diram_text": part("DIRAM", ".text"),
        "diram_data": part("DIRAM", ".data"),
        "diram_bss": part("DIRAM", ".bss"),
        "heap_start": elf_symbol(build / desc["app_elf"], "_heap_start"),
        "iram": layout["IRAM"]["used"],
        "psram_bss": part("External RAM", ".bss"),
    }
    maxima = {
        "image": app_partition_max(ROOT / "partitions.csv"),
        "diram": layout["DIRAM"]["total"],
        "iram": layout["IRAM"]["total"],
    }
    return figures, maxima, layout["DIRAM"]["total"]


def ceiling(v):
    return int(v, 0) if isinstance(v, str) else int(v)


def fmt(key, v):
    return f"`{v:#010x}`" if key in ADDRESSES else f"{v:,}"


def signed(v):
    return f"{v:+,}" if v else "0"


def report(figures, ceilings, sha, diram_total, maxima, base=None, base_name="main"):
    """base: main's figures (a dict; empty when they could not be had), or None for no "vs main" column at all."""
    rows, over = [], []
    for key, label in FIGURES:
        now, top, most = figures[key], ceilings.get(key), maxima.get(key)
        cap = f"{most:,} | {now * 100 / most:.1f}%" if most else "- | -"
        # Main's figure: the difference in bytes, an address's too (how far the internal heap's start moved)
        vs = "" if base is None else f" {signed(now - base[key]) if base and key in base else '?'} |"
        if top is None:
            rows.append(f"| {label} | {fmt(key, now)} |{vs} {cap} | - | - | no ceiling |")
            continue
        top = ceiling(top)
        delta = now - top
        status = "OK" if delta <= 0 else "**over budget**"
        if delta > 0:
            over.append(label)
        rows.append(f"| {label} | {fmt(key, now)} |{vs} {cap} | {fmt(key, top)} | {signed(delta)} | {status} |")
    head = ("all within budget" if not over else
            f"{len(over)} over budget ({', '.join(over)})")
    base_sha = (base or {}).get("_sha", "") if base is not None else ""
    vs_main = ("" if base is None else
               f"vs {base_name} is the figure minus {base_name}'s{f' at {base_sha}' if base_sha else ''}, built the "
               "same way (positive: this change adds that much). " if base else
               f"vs {base_name}: **{base_name}'s build could not be measured** (see the base-page and firmware-base "
               "jobs), so there is nothing to compare with. ")
    lines = [
        f"### Firmware size: {head}",
        "",
        f"Shipping build{f' of {sha}' if sha else ''}, in bytes. Report-only: size never fails CI. "
        f"{vs_main}"
        f"Max is what the figure can at most be (the app partition, the RAM there is), Used the share of it taken; "
        f"vs ceiling is the figure minus its ceiling (negative: room left).",
        "",
        "| Figure | Now |" + (f" vs {base_name} |" if base is not None else "") + " Max | Used | Ceiling | vs ceiling | |",
        "|---|--:|" + ("--:|" if base is not None else "") + "--:|--:|--:|--:|---|",
        *rows,
        "",
        f"DIRAM used {figures['diram']:,} of {diram_total:,}, its .text, .data and .bss together; the internal heap "
        "begins at `_heap_start`. IRAM is the 16 KB of SRAM0 beside the instruction cache, always full: the rest of the "
        "IRAM code is DIRAM .text. PSRAM's Max is the chip's 8 MB. Most of what it holds is not static: the "
        "recording's buffer alone (two minutes at 16 kHz, 3.84 MB) is allocated at boot. What is free at run time is "
        "measured on the board (test/device/perf_run.py `sys`), not here.",
        "",
        "Ceilings: `tools/size_budget.json`. To raise one on purpose, change it in the commit that needs the room and "
        "say what the room buys.",
    ]
    return "\n".join(lines) + "\n", over


def failure(sha, err, where="the build job's \"Size report\" step"):
    return (f"### Firmware size: the report failed\n\n"
            f"**The size report could not be produced{f' for {sha}' if sha else ''}**: `{err}`. "
            f"See {where}. Report-only: this does not fail CI.\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("build", type=Path, nargs="?", help="the build directory (not with --from-figures)")
    ap.add_argument("--budget", type=Path, default=ROOT / "tools/size_budget.json")
    ap.add_argument("--size-json", type=Path, help="esp_idf_size --format json2 output (default: run it on the map)")
    ap.add_argument("--summary", type=Path, help="append the table to this file ($GITHUB_STEP_SUMMARY)")
    ap.add_argument("--comment", type=Path, help="write the pull request comment's body here")
    ap.add_argument("--sha", default="", help="the commit, for the heading")
    ap.add_argument("--figures-out", type=Path, help="write what was measured here, as JSON (for --from-figures, --base)")
    ap.add_argument("--from-figures", type=Path, help="report what --figures-out wrote, in place of a build directory")
    ap.add_argument("--base", type=Path, help="main's figures (--figures-out of main's build): adds a vs main column")
    ap.add_argument("--base-sha", default="", help="main's commit, for the note under the heading")
    ap.add_argument("--base-name", default="main", help="the branch --base was built from (default: main)")
    a = ap.parse_args()
    if (a.build is None) == (a.from_figures is None):
        ap.error("give either a build directory or --from-figures")

    try:
        if a.from_figures:
            measured = json.loads(a.from_figures.read_text())
            figures, maxima, diram_total = measured["figures"], measured["maxima"], measured["diram_total"]
        else:
            if a.size_json:
                size = json.loads(a.size_json.read_text())
            else:
                desc = json.loads((a.build / "project_description.json").read_text())
                size = size_json(a.build / f"{desc['project_name']}.map")
            figures, maxima, diram_total = gather(a.build, size)
        if a.figures_out:
            a.figures_out.write_text(json.dumps({"sha": a.sha, "figures": figures, "maxima": maxima,
                                                 "diram_total": diram_total}, indent=1) + "\n")
        base = None
        if a.base:
            # Only figures this report has, as whole numbers: anything else in the file is a "?" in its row, and a
            # file with none (main's build failed, or its file is not there) a note in place of the comparison
            try:
                read = json.loads(a.base.read_text())["figures"]
                base = {k: read[k] for k, _ in FIGURES if isinstance(read.get(k), int)}
            except Exception as e:
                print(f"::warning title=Size report::{a.base_name}'s figures could not be read ({type(e).__name__}: {e})")
                base = {}
            if base:
                base["_sha"] = a.base_sha
        budget = json.loads(a.budget.read_text())
        maxima.update(budget.get("capacities", {}))
        text, over = report(figures, budget["ceilings"], a.sha, diram_total, maxima, base, a.base_name)
        status = 0
    except Exception as e:  # report-only: say so loudly, but in the summary and the comment, not by failing CI
        traceback.print_exc()
        err = f"{type(e).__name__}: {e}"
        if isinstance(e, subprocess.CalledProcessError):
            err += f" {e.stderr.strip()[-300:]}"
        where = "the size-diff job" if a.from_figures else "the build job's \"Size report\" step"
        text, over, status = failure(a.sha, err, where), [], 1
        print(f"::warning title=Size report::the size report could not be produced: {err}")

    print(text)
    for label in over:
        print(f"::warning title=Size over budget::{label} is over its ceiling in tools/size_budget.json")
    if a.summary:
        with a.summary.open("a") as f:
            f.write(text + "\n")
    if a.comment:
        a.comment.write_text(f"{MARKER}\n{text}")
    return status


if __name__ == "__main__":
    sys.exit(main())
