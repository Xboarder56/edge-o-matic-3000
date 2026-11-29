#!/usr/bin/env python3
"""Print the version for a test-channel build.

Test builds must sort above the release they were built after and below the next one, so devices
on the test channel are offered each new build (SemVer precedence, as lib/semver implements it):

  last tag v2.1.0-rc.6  ->  2.1.0-rc.6.dev.<n>   (rc.6 < rc.6.dev.<n> < rc.7)
  last tag v2.1.0       ->  2.1.1-dev.<n>        (2.1.0 < 2.1.1-dev.<n> < 2.1.1)

<n> is the build number (the CI run number), so every test build is newer than the one before.
The commit hash is added as build metadata, which version comparison ignores.

Usage: dev_version.py <build-number>
"""
import re
import subprocess
import sys

SEMVER = re.compile(r"^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?$")


def describe():
    out = subprocess.check_output(
        ["git", "describe", "--tags", "--long", "--abbrev=8", "--match", "v[0-9]*"], text=True
    ).strip()
    m = re.match(r"^v(.*)-(\d+)-g([0-9a-f]+)$", out)
    if not m:
        sys.exit("unexpected git describe output: %s" % out)
    return m.group(1), m.group(3)


def dev_version(tag, build, sha):
    m = SEMVER.match(tag)
    if not m:
        sys.exit("last tag v%s is not a SemVer version" % tag)
    major, minor, patch, pre = int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4)
    if pre:
        base = "%d.%d.%d-%s.dev.%d" % (major, minor, patch, pre, build)
    else:
        base = "%d.%d.%d-dev.%d" % (major, minor, patch + 1, build)
    return "%s+%s" % (base, sha) if sha else base


def main():
    if len(sys.argv) != 2 or not sys.argv[1].isdigit():
        sys.exit(__doc__)
    tag, sha = describe()
    print(dev_version(tag, int(sys.argv[1]), sha))


if __name__ == "__main__":
    main()
