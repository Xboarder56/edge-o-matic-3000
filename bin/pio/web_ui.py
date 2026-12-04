Import("env")

# Build the web UI page (web/ui/src -> web/ui/build/index.html.gz) before the firmware, which
# embeds it (src/CMakeLists.txt, EMBED_FILES; platformio.ini, board_build.embed_files). Plain
# Python: no Node and no network, so CI builds it as it is. The file is rewritten only when its
# bytes change, so an unchanged page does not relink the firmware. doc/WebUI.md.

import os
import sys

if "espidf" in (env.get("PIOFRAMEWORK") or []):
    ui_dir = os.path.join(env.subst("$PROJECT_DIR"), "web", "ui")
    sys.path.insert(0, ui_dir)
    try:
        import build_page
    finally:
        sys.path.remove(ui_dir)

    try:
        build_page.build_to(os.path.join(ui_dir, "build"))
    except build_page.BuildError as e:
        sys.stderr.write("Error: web UI build failed: %s\n" % e)
        env.Exit(1)
