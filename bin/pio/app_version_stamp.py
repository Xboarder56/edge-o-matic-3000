Import("env")

# Keep the app descriptor version (ESP-IDF PROJECT_VER) current in incremental builds.
#
# ESP-IDF fixes PROJECT_VER when CMake configures: EOM_VERSION if set (see CMakeLists.txt),
# otherwise `git describe --always --tags --dirty`. PlatformIO re-runs that configure step only
# when CMakeLists.txt, sdkconfig or the framework change, never for a new commit or a changed
# environment variable, so an incremental build could ship an image whose descriptor still names
# an earlier version (for example a test version from a previous EOM_VERSION build).
#
# This pre-script records the version the image should carry. When it differs from the version
# recorded for the last build, it removes CMakeCache.txt, which makes PlatformIO reconfigure.

import os
import subprocess

if "espidf" in (env.get("PIOFRAMEWORK") or []):
    build_dir = env.subst("$BUILD_DIR")
    project_dir = env.subst("$PROJECT_DIR")

    version = os.environ.get("EOM_VERSION", "").strip()
    if not version:
        try:
            version = subprocess.check_output(
                ["git", "-C", project_dir, "describe", "--always", "--tags", "--dirty"],
                stderr=subprocess.DEVNULL,
                text=True,
            ).strip()
        except (OSError, subprocess.CalledProcessError):
            version = "git-describe-unavailable"

    stamp = os.path.join(build_dir, "app_version.stamp")
    try:
        with open(stamp) as f:
            previous = f.read().strip()
    except FileNotFoundError:
        previous = None  # unknown (first build, or a build dir from before this script): reconfigure

    if previous != version:
        cache = os.path.join(build_dir, "CMakeCache.txt")
        if os.path.isfile(cache):
            print("App version is now %s (was %s); reconfiguring CMake." % (version, previous))
            os.remove(cache)
        os.makedirs(build_dir, exist_ok=True)
        with open(stamp, "w") as f:
            f.write(version + "\n")
