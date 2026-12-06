#!/usr/bin/env python3
"""The settings page the device serves: tools/portal/form.html -> the PAGE_FORM literal in main/provisioning.c.

  tools/portal_page.py           rewrite the literal from the HTML
  tools/portal_page.py --check   say whether the two agree (exit 1 if not); CI runs this

Edit form.html, never the literal. tools/preview_portal.py serves the result from a mock device, with no board.

form.html is the page as the browser gets it, written a line at a time:
  - a line that starts with //C is a comment for the C file and never reaches the browser;
  - every other line becomes one C string literal, and the lines are joined with nothing between them, so a space
    that must survive a line break is written at the start of the next line;
  - anything outside ASCII goes out as \\xHH bytes (UTF-8), and the literal is closed and reopened where the next
    character is a hex digit, which the escape would otherwise swallow.
Inside <script>, write non-ASCII as \\uXXXX: the page is served without a charset header.

The endpoint and model fields' value attributes, and the summary line above them, must be the firmware's defaults
in main/config_store.h: their reset buttons put those values back. The phrase fields must be PHRASES_MAX of them,
each with maxlength PHRASES_BYTES_MAX, their shared space (components/core/include/core/phrases.h), which the page's
script reads for its bar. Either mode fails while they differ.
"""
import re
import sys
import textwrap
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HTML = ROOT / "tools/portal/form.html"
C_FILE = ROOT / "main/provisioning.c"
DEFAULTS = ROOT / "main/config_store.h"
PHRASES = ROOT / "components/core/include/core/phrases.h"
NAME = "PAGE_FORM"
HEX = set("0123456789abcdefABCDEF")


def literal(line: str) -> str:
    out, after_escape = [], False
    for ch in line:
        raw = ch.encode()
        if len(raw) > 1:
            out.append("".join(f"\\x{b:02x}" for b in raw))
            after_escape = True
            continue
        if after_escape and ch in HEX:
            out.append('" "')
        after_escape = False
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "?" and out and out[-1].endswith("?"):
            out.append("\\?")  # "??x" would be a trigraph
        else:
            out.append(ch)
    return '    "' + "".join(out) + '"'


def convert(html: str) -> str:
    rows, comment = [f"static const char {NAME}[] ="], []
    for raw in html.splitlines():
        if raw.startswith("//C"):
            comment.append(raw[3:].strip())
            continue
        if comment:
            text = textwrap.wrap(" ".join(comment), width=74, break_on_hyphens=False)
            rows.append("    /* " + "\n     * ".join(text) + " */")
            comment = []
        rows.append(literal(raw))
    rows[-1] += ";"
    return "\n".join(rows) + "\n"


def stale_defaults(html: str) -> list:
    """Where the page's endpoint and model defaults differ from the firmware's."""
    h = DEFAULTS.read_text(encoding="utf-8")
    want, bad = {}, []
    for k in ("url", "model"):
        d = re.search(rf'#define\s+CONFIG_DEFAULT_STT_{k.upper()}\s+"([^"]*)"', h)
        v = re.search(rf"<input id={k} [^>]*\bvalue='([^']*)'", html)
        want[k] = d[1] if d else None
        if not d or not v or v[1] != d[1]:
            bad.append(f"the {k} field's value is {v[1] if v else None!r}; {DEFAULTS.name} has {want[k]!r}")
    host = re.sub(r"^\w+://", "", want["url"] or "").split("/")[0]  # as sv() in the page does
    summary = f"<span id=sv>{host} · {want['model']}</span>"
    if summary not in html:
        bad.append(f"the summary line should be {summary}")
    return bad


def stale_phrases(html: str) -> list:
    """Where the page's phrase fields differ from components/core/include/core/phrases.h: PHRASES_MAX of them,
    ph0 up, each with their shared space, PHRASES_BYTES_MAX, as its maxlength (the script's bar reads it there)."""
    h = PHRASES.read_text(encoding="utf-8")
    want = {k: int(re.search(rf"#define\s+{k}\s+(\d+)", h)[1]) for k in ("PHRASES_MAX", "PHRASES_BYTES_MAX")}
    fields = re.findall(r"<input id=(ph\d+) name=(ph\d+) maxlength=(\d+)", html)
    bad = []
    if [f[0] for f in fields] != [f"ph{i}" for i in range(want["PHRASES_MAX"])]:
        bad.append(f"{len(fields)} phrase fields, not ph0..ph{want['PHRASES_MAX'] - 1}")
    bad += [f"{i} has maxlength={m}, not {want['PHRASES_BYTES_MAX']}" for i, n, m in fields
            if i != n or int(m) != want["PHRASES_BYTES_MAX"]]
    return bad


def main() -> int:
    check = sys.argv[1:] == ["--check"]
    if sys.argv[1:] and not check:
        sys.exit(__doc__)
    block = convert(HTML.read_text(encoding="utf-8"))
    script = HTML.read_text(encoding="utf-8").split("<script>", 1)[-1]
    if any(ord(c) > 127 for line in script.splitlines() if not line.startswith("//C") for c in line):
        sys.exit(f"{HTML.relative_to(ROOT)}: non-ASCII inside <script>; write it as \\uXXXX")
    stale = stale_defaults(HTML.read_text(encoding="utf-8"))
    if stale:
        sys.exit(f"{HTML.relative_to(ROOT)} disagrees with {DEFAULTS.relative_to(ROOT)} on the service defaults:\n  "
                 + "\n  ".join(stale))
    stale = stale_phrases(HTML.read_text(encoding="utf-8"))
    if stale:
        sys.exit(f"{HTML.relative_to(ROOT)} disagrees with {PHRASES.relative_to(ROOT)} on the phrase fields:\n  "
                 + "\n  ".join(stale))
    src = C_FILE.read_text(encoding="utf-8")
    pattern = re.compile(
        rf'static const char {NAME}\[\] =\n(?:(?:\s*/\*.*?\*/)|(?:\s*"(?:[^"\\]|\\.)*"))*;\n', re.S)
    found = pattern.search(src)
    if not found:
        sys.exit(f"{NAME} not found in {C_FILE.relative_to(ROOT)}")
    if found.group(0) == block:
        print(f"{NAME} agrees with {HTML.relative_to(ROOT)}")
        return 0
    if check:
        print(f"{NAME} in {C_FILE.relative_to(ROOT)} is not what {HTML.relative_to(ROOT)} makes.\n"
              f"Run tools/portal_page.py (and edit the HTML, not the literal).", file=sys.stderr)
        return 1
    C_FILE.write_text(pattern.sub(lambda m: block, src, count=1), encoding="utf-8")
    print(f"{NAME} rewritten: {len(block.splitlines())} lines")
    return 0


if __name__ == "__main__":
    sys.exit(main())
