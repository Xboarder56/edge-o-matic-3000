#!/usr/bin/env python3
"""Write a device update feed into a copy of the gh-pages site.

Two channels share the site:
  stable  <pages>/             version.txt + index.html; changed only by releases
  test    <pages>/test/        version.txt + index.html (+ the test image); test builds and releases

The feed is the JSON the device's remote_update_url points at:
  {"version", "date", "assets": [{"role": "image", "name", "url"}]}

Only the files of the chosen channel are replaced; the other channel is left as it is.

A channel only moves forward: the new version must sort strictly above the one already published
(SemVer precedence, as the device's lib/semver compares, build metadata ignored). Otherwise nothing
is written and the exit code is 3, so a re-run of an old build, a branch behind the latest tag, or
tags published out of order can never offer devices an older build. Set FEED_FORCE=1 to publish an
older version on purpose (a rollback).

Usage:
  make_feed.py <pages-dir> stable <version> <image-url>
  make_feed.py <pages-dir> test   <version> <image-url> [<image-file-to-host>]
"""
import datetime
import json
import os
import re
import shutil
import sys

NOT_NEWER = 3
SEMVER = re.compile(r"^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?(?:\+[0-9A-Za-z.-]+)?$")


def _key(version):
    m = SEMVER.match(version.strip())
    if not m:
        sys.exit("not a SemVer version: %r" % version)
    return [int(m.group(1)), int(m.group(2)), int(m.group(3))], m.group(4)


def compare(a, b):
    """-1, 0 or 1 by SemVer precedence (build metadata ignored), matching lib/semver."""
    (core_a, pre_a), (core_b, pre_b) = _key(a), _key(b)
    if core_a != core_b:
        return -1 if core_a < core_b else 1
    if pre_a == pre_b:
        return 0
    if pre_a is None:  # a release sorts above its prereleases
        return 1
    if pre_b is None:
        return -1
    xs, ys = pre_a.split("."), pre_b.split(".")
    for x, y in zip(xs, ys):
        if x == y:
            continue
        if x.isdigit() and y.isdigit():
            return -1 if int(x) < int(y) else 1
        if x.isdigit() != y.isdigit():  # numeric identifiers sort below alphanumeric ones
            return -1 if x.isdigit() else 1
        return -1 if x < y else 1
    if len(xs) == len(ys):
        return 0
    return -1 if len(xs) < len(ys) else 1


def published_version(directory):
    try:
        with open(os.path.join(directory, "version.txt")) as f:
            current = f.read().strip()
    except FileNotFoundError:
        return None
    if current and not SEMVER.match(current):
        # Never let a damaged feed block every future publish.
        print("ignoring unreadable published version %r" % current, file=sys.stderr)
        return None
    return current or None


def write_feed(directory, version, name, url):
    os.makedirs(directory, exist_ok=True)
    feed = {
        "version": version,
        "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "assets": [{"role": "image", "name": name, "url": url}],
    }
    with open(os.path.join(directory, "version.txt"), "w") as f:
        f.write(version)
    with open(os.path.join(directory, "index.html"), "w") as f:
        json.dump(feed, f, separators=(",", ":"))


def main():
    if len(sys.argv) not in (5, 6) or sys.argv[2] not in ("stable", "test"):
        sys.exit(__doc__)
    pages, channel, version, url = sys.argv[1:5]
    image = sys.argv[5] if len(sys.argv) == 6 else None
    name = url.rsplit("/", 1)[-1]
    _key(version)  # reject a malformed version before touching anything

    channel_dir = pages if channel == "stable" else os.path.join(pages, "test")
    current = published_version(channel_dir)
    if current and compare(version, current) <= 0 and os.environ.get("FEED_FORCE") != "1":
        print(
            "%s feed already has %s; %s is not newer, so nothing was published "
            "(FEED_FORCE=1 to roll back on purpose)." % (channel, current, version),
            file=sys.stderr,
        )
        sys.exit(NOT_NEWER)

    if channel == "stable":
        if image:
            sys.exit("stable images are release assets; pass only their URL")
        write_feed(pages, version, name, url)
    else:
        test_dir = os.path.join(pages, "test")
        # Keep only the current test image so the site does not grow with every build.
        shutil.rmtree(test_dir, ignore_errors=True)
        os.makedirs(test_dir)
        if image:
            shutil.copyfile(image, os.path.join(test_dir, name))
        write_feed(test_dir, version, name, url)

    open(os.path.join(pages, ".nojekyll"), "a").close()
    print("%s feed: %s -> %s" % (channel, version, url))


if __name__ == "__main__":
    main()
