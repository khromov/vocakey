#!/usr/bin/env python3
"""The firmware the website's installer writes: the parts its manifest names, each at its own offset.

  python3 tools/web_firmware.py assemble BUILD_DIR SITE_DIR [--manifest FILE] [--partitions CSV]
  python3 tools/web_firmware.py check SITE_DIR [--manifest FILE] [--partitions CSV] [--merged PATH]

ESP Web Tools writes each part of web/static/manifest.json at its offset, erasing only the 4 KB sectors the part
covers, so the settings (the nvs partition) are never written and survive an update. Its "Erase device" box erases the
whole chip first, for a fresh start. One merged image at 0x0 would blank the settings with the 0xFF between its parts.

assemble takes the build's parts to where the manifest points under SITE_DIR. They are what `idf.py flash` and
tools/flash.sh write: BUILD_DIR/flash_args, offset for offset, or it stops. The build must be the shipping one (the
USB keyboard on, no delay before it). The installer keeps the bootloader's header as it is (flash mode, frequency and
size), so that must already say what flash_args says. The parts are checked as `check` checks them, in a scratch
directory, before anything is copied: a refused build leaves SITE_DIR as it was.

check fails unless the installer writes exactly:
  - at 0x0, the bootloader: a whole ESP32-S3 image (its segments, checksum and SHA-256), with the bootloader's
    descriptor, and the board's flash in its header (dio, 80m, 16MB);
  - at 0x8000, the partition table: the one partitions.csv describes, with nvs where installed boards keep it
    (INSTALLED_NVS below) and no factory app, which a blank otadata would start instead of ota_0;
  - a blank otadata, so the bootloader starts ota_0;
  - at ota_0's offset, the app: a whole ESP32-S3 image whose app descriptor names the project "vocakey";
and nothing over the nvs partition, and that the manifest asks before erasing. With --merged, the merged image (a path
under SITE_DIR) must be those same parts at their offsets with 0xFF between them. It prints the flash map.

FILE defaults to SITE_DIR/manifest.json, CSV to the partitions.csv beside this tools/ directory. CI assembles and
checks in its firmware job, then checks the assembled site again before it is published; tools/release.sh does the
same into web/static/. Python 3 only, no packages.
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import sys
import tempfile
from pathlib import Path, PurePosixPath

REPO = Path(__file__).resolve().parent.parent
SECTOR = 0x1000
PT_OFFSET = 0x8000  # CONFIG_PARTITION_TABLE_OFFSET
PT_MAX = 0xC00  # what IDF allows a partition table: it must leave its sector's last 1 KB alone

# Where every board installed so far keeps its settings. An update writes the new partition table but never NVS, so the
# table it ships must keep nvs exactly here. Moving it is not something an update can do: such a release has to make
# the installer erase, and say so, and then this changes with it.
INSTALLED_NVS = (0x9000, 0x6000)

# An ESP image: an 8-byte header, a 16-byte extended header, then its segments (8 bytes each: load address, length,
# then the data), padded so a checksum byte ends a 16-byte block, then a SHA-256 of all that when the extended header
# says so.
IMAGE_MAGIC = 0xE9
CHIP_ESP32S3 = 9  # the extended header's chip id, bytes 12-13
CHECKSUM_SEED = 0xEF
FIRST_SEGMENT_DATA = 0x20  # where a descriptor sits: the first segment's first bytes
BOOTLOADER_DESC_MAGIC = 0x50  # esp_bootloader_desc_t.magic_byte
APP_DESC_MAGIC = 0xABCD5432  # esp_app_desc_t.magic_word
APP_PROJECT_NAME_AT = FIRST_SEGMENT_DATA + 0x30  # esp_app_desc_t.project_name, 32 bytes
PROJECT_NAME = "vocakey"

# The first bytes of an ESP image's header: [2] flash mode, [3] size (high nibble) | frequency (low), for the ESP32-S3
FLASH_MODES = {"qio": 0, "qout": 1, "dio": 2, "dout": 3}
FLASH_FREQS = {"80m": 0xF, "40m": 0x0, "26m": 0x1, "20m": 0x2}
FLASH_SIZES = {"1MB": 0, "2MB": 1, "4MB": 2, "8MB": 3, "16MB": 4, "32MB": 5, "64MB": 6, "128MB": 7}
# The board's flash, as the bootloader's header must say it: the installer writes the header as it is
BOARD_FLASH = {"flash-mode": "dio", "flash-freq": "80m", "flash-size": "16MB"}

TYPES = {"app": 0x00, "data": 0x01}
SUBTYPES = {
    0x00: {"factory": 0x00, "test": 0x20, **{f"ota_{n}": 0x10 + n for n in range(16)}},
    0x01: {"ota": 0x00, "phy": 0x01, "nvs": 0x02, "coredump": 0x03, "nvs_keys": 0x04, "efuse": 0x05,
           "undefined": 0x06, "esphttpd": 0x80, "fat": 0x81, "spiffs": 0x82, "littlefs": 0x83},
}
APP_FACTORY, APP_OTA_0 = 0x00, 0x10
DATA_OTA, DATA_NVS = 0x00, 0x02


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
        need(type(p["offset"]) is int and p["offset"] >= 0, f"{path}: part {p['path']} has no offset")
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


def shipping_build(build_dir):
    """The build's own configuration: the USB keyboard on, with no debug delay. A bring-up build is never published."""
    config = json.loads((Path(build_dir) / "config" / "sdkconfig.json").read_text())
    need(config.get("VOCAKEY_ENABLE_HID") is True,
         f"{build_dir} is built without the USB keyboard (CONFIG_VOCAKEY_ENABLE_HID): a bring-up build?")
    need(config.get("VOCAKEY_HID_DELAY_MS", 0) == 0,
         f"{build_dir} holds the USB keyboard back (CONFIG_VOCAKEY_HID_DELAY_MS): a debug build")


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


def parse_partitions_csv(path):
    """partitions.csv as IDF reads it (name, type, subtype, offset, size[, flags]); every offset given."""
    def number(text, what):
        text = text.strip()
        scale = {"K": 1024, "M": 1024 * 1024}.get(text[-1:].upper(), 1)
        need(text != "", f"{path}: {what} has no value: give every partition its offset and size")
        return int(text[:-1] if scale > 1 else text, 0) * scale

    table = []
    for line in Path(path).read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        name, ptype, subtype, offset, size = [c.strip() for c in line.split(",")][:5]
        tcode = TYPES[ptype] if ptype in TYPES else int(ptype, 0)
        scode = SUBTYPES.get(tcode, {}).get(subtype)
        table.append({"type": tcode, "subtype": scode if scode is not None else int(subtype, 0),
                      "offset": number(offset, f"{name}'s offset"), "size": number(size, f"{name}'s size"),
                      "label": name})
    return table


def esp_image(data, what):
    """An ESP32-S3 image, whole: its header, every segment, the checksum after them and, when it has one, the SHA-256
    of it all, and nothing after that. Returns the header's flash mode and size/frequency bytes."""
    need(len(data) >= FIRST_SEGMENT_DATA + 4, f"the {what} is {len(data)} bytes, too short for an ESP image")
    magic, segments, mode, size_freq = data[0], data[1], data[2], data[3]
    need(magic == IMAGE_MAGIC, f"the {what} does not start with 0xE9, an ESP image's magic byte")
    chip = struct.unpack_from("<H", data, 12)[0]
    need(chip == CHIP_ESP32S3, f"the {what} is an image for chip id {chip}, not the ESP32-S3's ({CHIP_ESP32S3})")
    need(1 <= segments <= 16, f"the {what} says it has {segments} segments")
    at, checksum = 24, CHECKSUM_SEED
    for n in range(segments):
        need(at + 8 <= len(data), f"the {what} ends inside its segment {n}'s header: cut short?")
        length = struct.unpack_from("<I", data, at + 4)[0]
        at += 8
        need(at + length <= len(data), f"the {what}'s segment {n} runs past its end: cut short?")
        for b in data[at:at + length]:
            checksum ^= b
        at += length
    at += 15 - at % 16
    need(at < len(data) and data[at] == checksum, f"the {what}'s checksum does not match: damaged or cut short")
    end = at + 1
    if data[23] == 1:
        need(data[end:end + 32] == hashlib.sha256(data[:end]).digest(), f"the {what}'s SHA-256 does not match")
        end += 32
    need(len(data) == end, f"the {what} has {len(data) - end} bytes after its end")
    return mode, size_freq


def describe(p):
    kind = {v: k for k, v in TYPES.items()}.get(p["type"], hex(p["type"]))
    sub = {v: k for k, v in SUBTYPES.get(p["type"], {}).items()}.get(p["subtype"], hex(p["subtype"]))
    return f"{p['label']} ({kind}, {sub})"


def sectors(offset, length):
    """The bytes the installer erases to write `length` bytes at `offset`: whole 4 KB sectors."""
    return offset - offset % SECTOR, -(-(offset + length) // SECTOR) * SECTOR


def check(site, manifest_path, partitions_csv, merged=None, quiet=False):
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

    # The partition table, against its source and against where installed boards keep their settings
    need(PT_OFFSET in data, f"no part at {PT_OFFSET:#x}, the partition table")
    table = parse_partition_table(data[PT_OFFSET])
    source = parse_partitions_csv(partitions_csv)
    fields = lambda t: [(p["label"], p["type"], p["subtype"], p["offset"], p["size"]) for p in t]
    need(fields(table) == fields(source),
         f"the partition table part is not the one {partitions_csv} describes: a stale or foreign build?")
    by_kind = lambda t, s: [p for p in table if p["type"] == t and p["subtype"] == s]
    otadata, app, nvs = by_kind(0x01, DATA_OTA), by_kind(0x00, APP_OTA_0), by_kind(0x01, DATA_NVS)
    need(len(otadata) == 1 and len(app) == 1, "the partition table lacks otadata or ota_0")
    need([(p["offset"], p["size"]) for p in nvs] == [INSTALLED_NVS],
         "nvs is at " + (", ".join(f"{p['offset']:#x}+{p['size']:#x}" for p in nvs) or "nowhere")
         + f" in the partition table; installed boards keep their settings at {INSTALLED_NVS[0]:#x}"
         + f"+{INSTALLED_NVS[1]:#x}, and an update from the site would lose them")
    need(not by_kind(0x00, APP_FACTORY), "the partition table has a factory app: with a blank otadata the bootloader"
                                         " would start that, not the new app in ota_0")
    otadata, app, nvs = otadata[0], app[0], nvs[0]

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

    boot, image = data[0], data[app["offset"]]
    mode, size_freq = esp_image(boot, "bootloader")
    need(boot[FIRST_SEGMENT_DATA] == BOOTLOADER_DESC_MAGIC,
         "the bootloader part has no bootloader descriptor: is it the bootloader?")
    want = (FLASH_MODES[BOARD_FLASH["flash-mode"]],
            FLASH_SIZES[BOARD_FLASH["flash-size"]] << 4 | FLASH_FREQS[BOARD_FLASH["flash-freq"]])
    need((mode, size_freq) == want, f"the bootloader's header says flash {mode:#x} {size_freq:#x}; the board's is"
                                    f" {want[0]:#x} {want[1]:#x} ({', '.join(BOARD_FLASH.values())})")
    esp_image(image, "app")
    need(struct.unpack_from("<I", image, FIRST_SEGMENT_DATA)[0] == APP_DESC_MAGIC,
         "the app part has no app descriptor: is it the app?")
    name = image[APP_PROJECT_NAME_AT:APP_PROJECT_NAME_AT + 32].split(b"\0")[0].decode("ascii", "replace")
    need(name == PROJECT_NAME, f"the app part is the project {name!r}, not {PROJECT_NAME!r}")
    need(len(data[otadata["offset"]]) == otadata["size"] and set(data[otadata["offset"]]) == {0xFF},
         "the otadata part is not a blank otadata (all 0xFF, the partition's size): the new app might not start")

    written = []
    for offset in sorted(data):
        what, lo, hi = expected[offset]
        start, end = sectors(offset, len(data[offset]))
        need(lo <= start and end <= hi, f"the {what} ({len(data[offset])} bytes at {offset:#x}) runs past {hi:#x}")
        need(end <= nvs["offset"] or nvs["offset"] + nvs["size"] <= start,
             f"the {what} at {start:#x}-{end - 1:#x} would write over {describe(nvs)}, the settings")
        written.append((start, end, f"{what}: {Path(next(q['path'] for q in parts if q['offset'] == offset)).name},"
                                    f" {len(data[offset])} bytes"))

    if merged is not None:
        # The same parts in one file, for other flashers: each at its offset, 0xFF between them (which, written at
        # 0x0, is what blanks the settings), and nothing after the last
        whole = (Path(site) / merged).read_bytes()
        expect = bytearray(b"\xFF" * max(o + len(b) for o, b in data.items()))
        for offset, part in data.items():
            expect[offset:offset + len(part)] = part
        need(whole == expect, f"the merged image {merged} is not the installer's parts at their offsets"
                              " with 0xFF between them")

    if quiet:
        return
    rows = written + [(p["offset"], p["offset"] + p["size"],
                       describe(p) + (": never written, the settings stay" if p is nvs else ": not written"))
                      for p in table if not any(s <= p["offset"] < e for s, e, _ in written)]
    print(f"What the installer writes ({manifest_path}), and what it leaves:")
    for start, end, text in sorted(rows):
        print(f"  {start:#010x}-{end - 1:#010x}  {text}")
    print('"Erase device", ticked: the whole chip is erased first, then the same parts are written.')
    if merged is not None:
        print(f"{merged}: the same parts in one file, 0xFF between them.")


def assemble(build, site, manifest_path, partitions_csv):
    _, parts = load_manifest(manifest_path)
    opts, entries = parse_flash_args(build)
    offsets = sorted(p["offset"] for p in parts)
    need(offsets == sorted(entries), "the manifest's parts are at " + ", ".join(f"{o:#x}" for o in offsets)
         + f"; {build}/flash_args writes " + ", ".join(f"{o:#x}" for o in sorted(entries)))
    shipping_build(build)

    # The installer writes the bootloader's header as it is; idf.py flash would set it from flash_args
    header = (Path(build) / entries[0]).read_bytes()[:4]
    want = (FLASH_MODES[opts["flash-mode"]], FLASH_SIZES[opts["flash-size"]] << 4 | FLASH_FREQS[opts["flash-freq"]])
    need(len(header) == 4 and header[0] == IMAGE_MAGIC and (header[2], header[3]) == want,
         f"the bootloader's header says {header[2:4].hex(' ')}, flash_args {want[0]:#04x} {want[1]:#04x}")

    # Checked where nothing serves them, then copied in: a refused build leaves the site as it was
    with tempfile.TemporaryDirectory() as scratch:
        for p in parts:
            dst = Path(scratch) / p["path"]
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(Path(build) / entries[p["offset"]], dst)
        check(scratch, manifest_path, partitions_csv, quiet=True)
        for p in parts:
            src, dst = Path(scratch) / p["path"], Path(site) / p["path"]
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, dst)
            print(f"{p['offset']:#08x}  {Path(build) / entries[p['offset']]} -> {dst}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("assemble", help="copy the build's parts to where the manifest points, once they pass check")
    a.add_argument("build")
    a.add_argument("site")
    a.add_argument("--manifest")
    a.add_argument("--partitions", default=str(REPO / "partitions.csv"))
    c = sub.add_parser("check", help="what the installer writes; fails on anything off")
    c.add_argument("site")
    c.add_argument("--manifest")
    c.add_argument("--partitions", default=str(REPO / "partitions.csv"))
    c.add_argument("--merged", help="the merged image, as a path under SITE_DIR, to check against the parts")
    args = ap.parse_args()
    manifest = args.manifest or str(Path(args.site) / "manifest.json")
    try:
        if args.cmd == "assemble":
            assemble(args.build, args.site, manifest, args.partitions)
        else:
            check(args.site, manifest, args.partitions, merged=args.merged)
    except (Failed, OSError, KeyError, ValueError, IndexError, struct.error) as e:
        # In GitHub Actions, an annotation on the run
        print(f"{'::error::' if os.environ.get('GITHUB_ACTIONS') else 'error: '}{e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
