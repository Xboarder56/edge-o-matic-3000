#!/usr/bin/env python3
"""Write a device update feed into a copy of the gh-pages site.

Two channels share the site:
  stable  <pages>/             version.txt + index.html; changed only by releases
  test    <pages>/test/        version.txt + index.html (+ the test image); test builds and releases

The feed is the JSON the device's remote_update_url points at:
  {"version", "date", "assets": [{"role": "image", "name", "url"}]}

Only the files of the chosen channel are replaced; the other channel is left as it is.

Usage:
  make_feed.py <pages-dir> stable <version> <image-url>
  make_feed.py <pages-dir> test   <version> <image-url> [<image-file-to-host>]
"""
import datetime
import json
import os
import shutil
import sys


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
