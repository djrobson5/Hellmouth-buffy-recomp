#!/usr/bin/env python3
"""Makes the Android app's own launcher icon: the plain letter H of Buffy.exe's icon (tools/make_exe_icon.py draws it), at the sizes of the
five launcher densities, as <res>/mipmap-<density>/ic_launcher.png. Nothing in it comes from the game, its disc or its art, so it ships. (The
Mac's counterpart is tools/make_app_icon.py. Unlike the Mac app, the Android app has no icon made from the player's disc at all.)

    tools/make_android_icon.py <res folder>

Standard library only; the output is the same bytes every time, which is how tools/audit_android_package.py knows the icon in an APK is this one:
it draws the pictures again with expected() and compares them with the ones the APK holds.
"""
import importlib.util
import os
import sys

# the launcher icon's size in pixels for each density
DENSITIES = {"mdpi": 48, "hdpi": 72, "xhdpi": 96, "xxhdpi": 144, "xxxhdpi": 192}


def expected():
    """density -> the PNG's bytes."""
    here = os.path.dirname(os.path.abspath(__file__))
    spec = importlib.util.spec_from_file_location("make_exe_icon", os.path.join(here, "make_exe_icon.py"))
    draw = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(draw)
    draw.SAMPLES = 4
    return {density: draw.png(draw.render(size)) for density, size in DENSITIES.items()}


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    res = os.path.abspath(sys.argv[1])
    for density, data in expected().items():
        folder = os.path.join(res, "mipmap-" + density)
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, "ic_launcher.png"), "wb") as f:
            f.write(data)
    print("%s: ic_launcher.png in %s" % (res, ", ".join("mipmap-%s (%d)" % (d, s) for d, s in DENSITIES.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
