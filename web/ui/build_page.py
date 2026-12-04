#!/usr/bin/env python3
"""Build the web UI page: web/ui/src -> web/ui/build/index.html.gz (doc/WebUI.md).

One HTML file with the CSS and JS inlined, lightly minified, gzipped. The firmware embeds the .gz
(src/CMakeLists.txt, EMBED_FILES) and serves it at GET /ui. bin/pio/web_ui.py runs this before
every firmware build, so neither CI nor a developer needs Node or a network.

The minifier is deliberately simple and line-based, so it cannot change what the code means:
  - JS: lines are trimmed; blank lines, whole-line // comments and block comments that start a
    line are dropped. Lines stay separate (no reliance on semicolons). A template literal may not
    span lines (checked: the build fails rather than corrupt one).
  - CSS: comments removed, whitespace collapsed.
  - HTML: lines trimmed, comments removed.

usage: build_page.py [--out DIR] [--no-minify] [--quiet]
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


class BuildError(Exception):
    pass


def _read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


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


def build(minify=True):
    """Return (html bytes, gz bytes)."""
    html = _read(os.path.join(SRC, "index.html"))
    css = _read(os.path.join(SRC, "style.css"))
    js_parts = []
    for name in JS_FILES:
        text = _read(os.path.join(SRC, "js", name))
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


def build_to(out_dir, minify=True, quiet=False):
    data, gz = build(minify)
    if len(gz) > BUDGET_GZ:
        raise BuildError(f"the gzipped page is {len(gz)} bytes, over the {BUDGET_GZ}-byte budget")
    os.makedirs(out_dir, exist_ok=True)
    changed = _write_if_changed(os.path.join(out_dir, "index.html.gz"), gz)
    _write_if_changed(os.path.join(out_dir, "index.html"), data)
    if not quiet:
        print(
            "web UI: %d bytes, %d gzipped%s"
            % (len(data), len(gz), "" if changed else " (unchanged)")
        )
    return data, gz


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=os.path.join(HERE, "build"))
    ap.add_argument("--no-minify", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args(argv)
    try:
        build_to(args.out, not args.no_minify, args.quiet)
    except BuildError as e:
        print("web UI build failed: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
