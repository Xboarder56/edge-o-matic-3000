#!/usr/bin/env python3
"""Build the web UI page: web/ui/src -> web/ui/build/index.html.gz (doc/WebUI.md).

One HTML file with the CSS and JS inlined, lightly minified, gzipped. The firmware embeds the .gz
(src/CMakeLists.txt, EMBED_FILES) and serves it to a plain GET /. bin/pio/web_ui.py runs this
before every firmware build, so neither CI nor a developer needs Node or a network.

Development-only code sits between "// @dev-begin" and "// @dev-end" lines in the JS. Only --dev
keeps it (into web/ui/build-dev unless --out says otherwise). The production page, the one the
firmware embeds, must not read the URL's query at all: a link could otherwise point the page at
another server, which could then show a stopped motor while it runs and swallow STOP. The build
fails if it does (PROD_FORBIDDEN).

The minifier is deliberately simple and line-based, so it cannot change what the code means:
  - JS: lines are trimmed; blank lines, whole-line // comments and block comments that start a
    line are dropped. Lines stay separate (no reliance on semicolons). A template literal may not
    span lines (checked: the build fails rather than corrupt one).
  - CSS: comments removed, whitespace collapsed.
  - HTML: lines trimmed, comments removed.

usage: build_page.py [--out DIR] [--no-minify] [--quiet] [--dev]
"""
import argparse
import gzip
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "src")

# Concatenated in this order into one script (no modules: one file, one request).
JS_FILES = [
    "util.js",
    "conn.js",
    "store.js",
    "chart.js",
    "ui.js",
    "settings_meta.js",
    "page_live.js",
    "page_control.js",
    "page_settings.js",
    "page_recordings.js",
    "page_plugins.js",
    "page_device.js",
    "app.js",
]

# Budget for the gzipped page (doc/WebUI.md, "Limits").
BUDGET_GZ = 60 * 1024

DEV_BEGIN = "// @dev-begin"
DEV_END = "// @dev-end"

# Never in the production page: anything that reads the URL's query or names a "ws" parameter, and
# the dev markers (in case a block leaks).
PROD_FORBIDDEN = [
    r"location\s*\.\s*(search|href)",
    r"URLSearchParams",
    r"[?&]ws\b",
    r"\.get\(\s*['\"`]ws['\"`]",
    r"@dev-(begin|end)",
]


class BuildError(Exception):
    pass


def _read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def strip_dev(text, name="js", dev=False):
    """Drop the lines from a "// @dev-begin" line to its "// @dev-end" line, unless dev."""
    out = []
    begin = None
    for n, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if line == DEV_BEGIN:
            if begin is not None:
                raise BuildError(f"{name}:{n}: {DEV_BEGIN} inside another")
            begin = n
            continue
        if line == DEV_END:
            if begin is None:
                raise BuildError(f"{name}:{n}: {DEV_END} without {DEV_BEGIN}")
            begin = None
            continue
        if begin is None or dev:
            out.append(raw)
    if begin is not None:
        raise BuildError(f"{name}:{begin}: {DEV_BEGIN} without {DEV_END}")
    return "\n".join(out) + "\n"


def check_production(html):
    """The firmware's page must hold no development code (see the top of this file)."""
    found = [p for p in PROD_FORBIDDEN if re.search(p, html)]
    if found:
        raise BuildError("the production page contains development-only code: " + ", ".join(found))


def minify_js(text, name="js"):
    out = []
    in_block = False
    for n, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if raw.count("`") % 2:
            raise BuildError(f"{name}:{n}: a template literal may not span lines")
        if in_block:
            if "*/" in line:
                in_block = False
                rest = line.split("*/", 1)[1].strip()
                if rest:
                    raise BuildError(f"{name}:{n}: code after a block comment on the same line")
            continue
        if not line or line.startswith("//"):
            continue
        if line.startswith("/*"):
            if "*/" not in line[2:]:
                in_block = True
                continue
            rest = line[2:].split("*/", 1)[1].strip()
            if not rest:
                continue
            line = rest
        out.append(line)
    if in_block:
        raise BuildError(f"{name}: unterminated block comment")
    return "\n".join(out)


def minify_css(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"\s+", " ", text)
    text = re.sub(r"\s*([{};:,>])\s*", r"\1", text)
    text = text.replace(";}", "}")
    return text.strip()


def minify_html(text):
    text = re.sub(r"<!--.*?-->", "", text, flags=re.S)
    return "\n".join(line.strip() for line in text.splitlines() if line.strip())


def build(minify=True, dev=False):
    """Return (html bytes, gz bytes)."""
    html = _read(os.path.join(SRC, "index.html"))
    css = _read(os.path.join(SRC, "style.css"))
    js_parts = []
    for name in JS_FILES:
        text = strip_dev(_read(os.path.join(SRC, "js", name)), name, dev)
        js_parts.append(minify_js(text, name) if minify else text)
    js = "\n".join(js_parts)
    if minify:
        css = minify_css(css)
        html = minify_html(html)
    for marker in ("/*@CSS@*/", "/*@JS@*/"):
        if html.count(marker) != 1:
            raise BuildError(f"index.html must hold {marker} once")
    if "</script" in js.lower():
        raise BuildError("the script may not contain '</script'")
    # Wrapped so nothing leaks into the global scope.
    html = html.replace("/*@CSS@*/", css).replace(
        "/*@JS@*/", '"use strict";(function(){\n' + js + "\n})();"
    )
    if not dev:
        check_production(html)
    data = html.encode("utf-8")
    gz = gzip.compress(data, compresslevel=9, mtime=0)
    return data, gz


def _write_if_changed(path, data):
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return False
    except FileNotFoundError:
        pass
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)
    return True


def build_to(out_dir, minify=True, quiet=False, dev=False):
    data, gz = build(minify, dev)
    if len(gz) > BUDGET_GZ:
        raise BuildError(f"the gzipped page is {len(gz)} bytes, over the {BUDGET_GZ}-byte budget")
    os.makedirs(out_dir, exist_ok=True)
    changed = _write_if_changed(os.path.join(out_dir, "index.html.gz"), gz)
    _write_if_changed(os.path.join(out_dir, "index.html"), data)
    if not quiet:
        print(
            "web UI%s: %d bytes, %d gzipped%s"
            % (" (dev build)" if dev else "", len(data), len(gz), "" if changed else " (unchanged)")
        )
    return data, gz


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", help="default web/ui/build, or web/ui/build-dev with --dev")
    ap.add_argument("--no-minify", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--dev", action="store_true", help="keep the development-only code (never for the firmware)")
    args = ap.parse_args(argv)
    out = args.out or os.path.join(HERE, "build-dev" if args.dev else "build")
    if args.dev and os.path.abspath(out) == os.path.join(HERE, "build"):
        print("web UI build failed: a --dev build may not go to web/ui/build, which the firmware embeds", file=sys.stderr)
        return 1
    try:
        build_to(out, not args.no_minify, args.quiet, args.dev)
    except BuildError as e:
        print("web UI build failed: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
