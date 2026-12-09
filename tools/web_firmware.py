#!/usr/bin/env python3
"""The firmware the website's installer writes: the parts its manifest names, each at its own offset.

  python3 tools/web_firmware.py assemble BUILD_DIR SITE_DIR [--manifest FILE]
  python3 tools/web_firmware.py check SITE_DIR [--manifest FILE]

ESP Web Tools writes each part of web/static/manifest.json at its offset, erasing only the 4 KB sectors the part
covers, so the settings (the nvs partition) are never written and survive an update. Its "Erase device" box erases the
whole chip first, for a fresh start. One merged image at 0x0 would blank the settings with the 0xFF between its parts.

assemble copies the build's parts to where the manifest points under SITE_DIR. They are what `idf.py flash` and
tools/flash.sh write: BUILD_DIR/flash_args, offset for offset, or it stops. The installer keeps the bootloader's
header as it is (flash mode, frequency and size), so that must already say what flash_args says.

check fails unless the installer writes exactly the bootloader (0xE9) at 0, the partition table at 0x8000, a blank
otadata (the bootloader then starts ota_0) and the app (0xE9) at their partitions' offsets, read from that partition
table; nothing over the nvs partition; and the manifest asks before erasing. It prints the flash map.

FILE defaults to SITE_DIR/manifest.json. CI assembles in its firmware job and checks the assembled site;
tools/release.sh does both into web/static/. Python 3 only, no packages.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
from pathlib import Path, PurePosixPath

SECTOR = 0x1000
PT_OFFSET = 0x8000  # CONFIG_PARTITION_TABLE_OFFSET
PT_MAX = 0xC00  # what IDF allows a partition table: it must leave its sector's last 1 KB alone
IMAGE_MAGIC = 0xE9

# The first bytes of an ESP image's header: [2] flash mode, [3] size (high nibble) | frequency (low), for the ESP32-S3
FLASH_MODES = {"qio": 0, "qout": 1, "dio": 2, "dout": 3}
FLASH_FREQS = {"80m": 0xF, "40m": 0x0, "26m": 0x1, "20m": 0x2}
FLASH_SIZES = {"1MB": 0, "2MB": 1, "4MB": 2, "8MB": 3, "16MB": 4, "32MB": 5, "64MB": 6, "128MB": 7}

TYPES = {0x00: "app", 0x01: "data"}
DATA_SUBTYPES = {0x00: "ota", 0x01: "phy", 0x02: "nvs", 0x03: "coredump", 0x04: "nvs_keys", 0x82: "spiffs"}
APP_OTA_0 = 0x10


class Failed(Exception):
    pass


def need(ok, message):
    if not ok:
        raise Failed(message)


def load_manifest(path):
    manifest = json.loads(Path(path).read_text())
    need(len(manifest.get("builds", [])) == 1, f"{path}: one build expected")
    build = manifest["builds"][0]
    need(build.get("chipFamily") == "ESP32-S3", f"{path}: the build is not for the ESP32-S3")
    parts = build.get("parts", [])
    for p in parts:
        rel = PurePosixPath(p["path"])
        need(not rel.is_absolute() and ".." not in rel.parts and ":" not in p["path"],
             f"{path}: part {p['path']} is not a path under the site")
        need(isinstance(p["offset"], int) and p["offset"] >= 0, f"{path}: part {p['path']} has no offset")
    return manifest, parts


def parse_flash_args(build_dir):
    """flash_args: a line of --flash-* options, then one 'OFFSET FILE' per line (FILE relative to BUILD_DIR)."""
    opts, entries = {}, {}
    for line in (Path(build_dir) / "flash_args").read_text().splitlines():
        words = line.split()
        if not words:
            continue
        if words[0].startswith("--"):
            for k, v in zip(words[::2], words[1::2]):
                opts[k.lstrip("-").replace("_", "-")] = v
        else:
            entries[int(words[0], 0)] = words[1]
    return opts, entries


def parse_partition_table(data):
    """The binary table IDF writes at 0x8000: 32-byte entries (0xAA 0x50 ...), then an MD5 entry (0xEB 0xEB ...)."""
    need(len(data) <= PT_MAX, f"the partition table is {len(data)} bytes, more than {PT_MAX}")
    table = []
    for at in range(0, len(data), 32):
        entry = data[at:at + 32]
        if entry[:2] == b"\xAA\x50":
            ptype, subtype = entry[2], entry[3]
            offset = int.from_bytes(entry[4:8], "little")
            size = int.from_bytes(entry[8:12], "little")
            label = entry[12:28].rstrip(b"\0").decode("ascii", "replace")
            table.append({"type": ptype, "subtype": subtype, "offset": offset, "size": size, "label": label})
        elif entry[:2] == b"\xEB\xEB":
            need(entry[16:32] == hashlib.md5(data[:at]).digest(), "the partition table's MD5 does not match")
            return table
        else:
            break
    raise Failed("the partition table has no MD5 entry: is it a partition table?")


def describe(p):
    kind = TYPES.get(p["type"], hex(p["type"]))
    sub = DATA_SUBTYPES.get(p["subtype"], hex(p["subtype"])) if p["type"] == 0x01 else (
        "factory" if p["subtype"] == 0 else f"ota_{p['subtype'] - APP_OTA_0}" if 0x10 <= p["subtype"] < 0x20
        else hex(p["subtype"]))
    return f"{p['label']} ({kind}, {sub})"


def sectors(offset, length):
    """The bytes the installer erases to write `length` bytes at `offset`: whole 4 KB sectors."""
    return offset - offset % SECTOR, -(-(offset + length) // SECTOR) * SECTOR


def check(site, manifest_path):
    manifest, parts = load_manifest(manifest_path)
    # Without it, ESP Web Tools erases the whole chip on every install to a device without Improv (this one)
    need(manifest.get("new_install_prompt_erase") is True,
         "the manifest must set new_install_prompt_erase: without it every install erases the settings")
    data = {}
    for p in parts:
        f = Path(site) / p["path"]
        need(f.is_file(), f"the manifest points at {f}, which is not there")
        data[p["offset"]] = f.read_bytes()
        need(len(data[p["offset"]]) > 0, f"{f} is empty")
        need(p["offset"] % SECTOR == 0, f"{p['path']} starts at {p['offset']:#x}, not on a 4 KB sector")
    need(len(data) == len(parts), "two parts at one offset")

    need(PT_OFFSET in data, f"no part at {PT_OFFSET:#x}, the partition table")
    table = parse_partition_table(data[PT_OFFSET])
    by_kind = lambda t, s: [p for p in table if p["type"] == t and p["subtype"] == s]
    otadata, app, nvs = by_kind(0x01, 0x00), by_kind(0x00, APP_OTA_0), by_kind(0x01, 0x02)
    need(len(otadata) == 1 and len(app) == 1 and nvs, "the partition table lacks otadata, ota_0 or nvs")
    otadata, app = otadata[0], app[0]

    # What each part must be, and the flash it may cover
    expected = {
        0: ("bootloader", 0, PT_OFFSET),
        PT_OFFSET: ("partition table", PT_OFFSET, PT_OFFSET + SECTOR),
        otadata["offset"]: ("otadata, blank", otadata["offset"], otadata["offset"] + otadata["size"]),
        app["offset"]: ("app", app["offset"], app["offset"] + app["size"]),
    }
    need(sorted(data) == sorted(expected),
         "the parts are at " + ", ".join(f"{o:#x}" for o in sorted(data)) + "; expected "
         + ", ".join(f"{o:#x}" for o in sorted(expected)) + " (bootloader, partition table, otadata, ota_0)")
    need(data[0][0] == IMAGE_MAGIC, "the bootloader part does not start with 0xE9, an ESP image's magic byte")
    need(data[app["offset"]][0] == IMAGE_MAGIC, "the app part does not start with 0xE9, an ESP image's magic byte")
    need(len(data[otadata["offset"]]) == otadata["size"] and set(data[otadata["offset"]]) == {0xFF},
         "the otadata part is not a blank otadata (all 0xFF, the partition's size): the new app might not start")

    written = []
    for offset in sorted(data):
        what, lo, hi = expected[offset]
        start, end = sectors(offset, len(data[offset]))
        need(lo <= start and end <= hi, f"the {what} ({len(data[offset])} bytes at {offset:#x}) runs past {hi:#x}")
        for p in nvs:
            need(end <= p["offset"] or p["offset"] + p["size"] <= start,
                 f"the {what} at {start:#x}-{end - 1:#x} would write over {describe(p)}, the settings")
        written.append((start, end, f"{what}: {Path(next(q['path'] for q in parts if q['offset'] == offset)).name},"
                                    f" {len(data[offset])} bytes"))

    rows = written + [(p["offset"], p["offset"] + p["size"],
                       describe(p) + (": never written, the settings stay" if p in nvs else ": not written"))
                      for p in table if not any(s <= p["offset"] < e for s, e, _ in written)]
    print(f"What the installer writes ({manifest_path}), and what it leaves:")
    for start, end, text in sorted(rows):
        print(f"  {start:#010x}-{end - 1:#010x}  {text}")
    print('"Erase device", ticked: the whole chip is erased first, then the same parts are written.')


def assemble(build, site, manifest_path):
    _, parts = load_manifest(manifest_path)
    opts, entries = parse_flash_args(build)
    offsets = sorted(p["offset"] for p in parts)
    need(offsets == sorted(entries), "the manifest's parts are at " + ", ".join(f"{o:#x}" for o in offsets)
         + f"; {build}/flash_args writes " + ", ".join(f"{o:#x}" for o in sorted(entries)))
    for p in parts:
        src, dst = Path(build) / entries[p["offset"]], Path(site) / p["path"]
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        print(f"{p['offset']:#08x}  {src} -> {dst}")

    # The installer writes the bootloader's header as it is; idf.py flash would set it from flash_args
    header = (Path(build) / entries[0]).read_bytes()[:4]
    want = (FLASH_MODES[opts["flash-mode"]], FLASH_SIZES[opts["flash-size"]] << 4 | FLASH_FREQS[opts["flash-freq"]])
    need(header[0] == IMAGE_MAGIC and (header[2], header[3]) == want,
         f"the bootloader's header says {header[2]:#x} {header[3]:#x}, flash_args {want[0]:#x} {want[1]:#x}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("assemble", help="copy the build's parts to where the manifest points")
    a.add_argument("build")
    a.add_argument("site")
    a.add_argument("--manifest")
    c = sub.add_parser("check", help="what the installer writes; fails on anything off")
    c.add_argument("site")
    c.add_argument("--manifest")
    args = ap.parse_args()
    manifest = args.manifest or str(Path(args.site) / "manifest.json")
    try:
        if args.cmd == "assemble":
            assemble(args.build, args.site, manifest)
        else:
            check(args.site, manifest)
    except (Failed, OSError, KeyError, ValueError) as e:
        # In GitHub Actions, an annotation on the run
        print(f"{'::error::' if os.environ.get('GITHUB_ACTIONS') else 'error: '}{e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
