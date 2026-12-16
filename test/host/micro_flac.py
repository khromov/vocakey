"""Where the host tests find esphome/micro-flac, the FLAC encoder the device uploads with (main/flac_upload.cpp).

Prints a directory with its sources: the firmware build's copy (managed_components/, after any `tools/idf.sh build`)
when it is the version dependencies.lock pins, else that version from the ESP Component Registry, downloaded once into
test/host/.micro-flac/ and checked against its SHA-256 below. A new version in dependencies.lock needs its hash here.
"""
import hashlib
import io
import re
import sys
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
SHA256 = {
    "0.4.1": "4b23efb544c33e0cfff9372d9a7df51691b7b23c0bc95e8784bff859d5680f5f",
}


def pinned():
    """The version dependencies.lock gives micro-flac: its entry's own `version:` line, indented once below it."""
    inside = False
    for line in (ROOT / "dependencies.lock").read_text().splitlines():
        if re.match(r"^  \S", line):
            inside = line.strip() == "esphome/micro-flac:"
        elif inside and line.startswith("    version: "):
            return line.split(": ", 1)[1].strip()
    sys.exit("micro_flac.py: no esphome/micro-flac in dependencies.lock")


def version_of(d):
    m = re.search(r"^version: (\S+)", (d / "idf_component.yml").read_text(), re.M)
    return m.group(1) if m else None


def main():
    v = pinned()
    built = ROOT / "managed_components" / "esphome__micro-flac"
    if (built / "idf_component.yml").exists() and version_of(built) == v:
        print(built)
        return
    cache = HERE / ".micro-flac" / v
    if not (cache / "src" / "flac_encoder.cpp").exists():
        if v not in SHA256:
            sys.exit(f"micro_flac.py: no SHA-256 for micro-flac {v}: add it to SHA256")
        url = f"https://components-file.espressif.com/components/esphome/micro-flac/{v}/esphome__micro-flac-v{v}.zip"
        data = urllib.request.urlopen(url, timeout=60).read()
        got = hashlib.sha256(data).hexdigest()
        if got != SHA256[v]:
            sys.exit(f"micro_flac.py: {url} has SHA-256 {got}, not {SHA256[v]}")
        zipfile.ZipFile(io.BytesIO(data)).extractall(cache)
    print(cache)


if __name__ == "__main__":
    main()
