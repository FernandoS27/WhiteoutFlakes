#!/usr/bin/env python3
"""The settings round trip (MAINTAINABILITY_REDESIGN_PLAN.md section 3.3).

The viewer reads a settings file with every key off its default and writes
it again (`--settings-round-trip`, harness/settings_round_trip.h); the two
are compared key by key. A key that does not come back the same is a key a
move lost: its reader or its writer, or the state between them.

    settings-round-trip.py <viewer> --out <dir> [--fixed <off.ini>]

1. The viewer runs with no settings file beside it: what it writes is every
   key at its default (<dir>/defaults.ini).
2. Each value is moved off its default by the rules below (<dir>/off.ini).
   With --fixed, that file is used instead, so a gate always loads the same
   one; a key the defaults have and it lacks is reported as new.
3. The viewer runs with that file beside it and writes it again
   (<dir>/written.ini). Every key of the file must come back with its value.

The viewer's folder must hold no settings file of its own. Exit 0 when every
key came back, 1 otherwise.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# A value off its default where the rules below would not give a valid one:
# a word from a fixed list, or a number in a range. Keyed `Section.Key`.
OFF = {
    "Display.DefaultBackend": "vulkan",
    "Display.Language": "de",
    "Display.AoQuality": "1",
    "Display.IblMode": "2",
    "Display.LightingMode": "1",
    "Display.ShadowCascades": "2",
    "Display.FogMode": "2",
    "Display.Tileset": "1",
    "Display.D2rAntialiasing": "2",
    "Display.DncModel": "Environment/DNC/DNCFelwood/DNCFelwoodUnit/DNCFelwoodUnit.mdl",
    "Display.WowShadowMode": "2",
    "Display.WowShadowNumCascades": "2",
    "Display.WowShadowTextureSize": "1024",
    "Display.WowSsao": "2",
    "Export.CameraMode": "orbit",
    "Export.DurationMode": "fixed",
    "Export.Fill": "hold_last",
    "Export.Format": "gif",
    "Export.OrbitSubject": "model",
    "Export.OrbitTiming": "revolutions",
    "Export.CameraPreset": "0",
    "IO.Product": "sc2",
    "Input.Mouse": "left",
    "Input.ViewDrag": "look",
    "ReferencePlanes.Object": "90.0000,80.0000,70.0000",
    "StorageExplorer.View": "tree",
    "StorageExplorer.Game": "sc2",
    "Viewer.InterfaceTheme": "light",
    "Viewer.ColorTheme": "ember",
    # Clamped to a range, or bounded (edit_defaults.cpp's Visit).
    "Edit.BrushTarget": "0.500000",
    "Edit.EffectsQuality": "3",
    "Edit.EffectsTurn": "1",
    "Edit.NoMaterialColor": "0.500,0.640,0.680",
    "Edit.NormalsLineLength": "0.025000",
    "Edit.PhysicsJointKind": "5",
    "Edit.PhysicsPickFilter": "3",
    "Edit.PhysicsSimulateSpeed": "0.500000",
    "Edit.SkinDepth": "1",
    "Edit.SkinLimit": "3",
    "Edit.SkinPrune": "0.020000",
    "Edit.SkinSmoothPasses": "2",
    "Edit.SkinSoften": "0.500000",
    "Edit.WeightOpacity": "0.300000",
}

# Keys that cannot leave their default here, each with why. They are loaded
# at it and still compared.
AT_DEFAULT = {
    # A clip of the recipe names one of the model's sequences, and the run has
    # no model: a count above 0 writes clips the file cannot name.
    "Export.ClipCount": "0",
    # The Effects workspace's view has the one row; another is no view of it.
    "Viewport.effects.View": "0",
}

# Keys the file holds only once there is something to write them for: one
# reference plane (`ReferencePlanes.Count` comes off its 0), each value off a
# new plane's.
ADDED = {
    "ReferencePlanes.0.Anchor": "3",
    "ReferencePlanes.0.Box": "0.1000,0.2000,0.5000,0.6000",
    "ReferencePlanes.0.Distance": "12.5000",
    "ReferencePlanes.0.Draw": "Over",
    "ReferencePlanes.0.FitBox": "1",
    "ReferencePlanes.0.Grid": "1",
    "ReferencePlanes.0.GridColor": "0.2500,0.5500,0.8500,0.6000",
    "ReferencePlanes.0.GridMajor": "4",
    "ReferencePlanes.0.GridStep": "25.0000",
    "ReferencePlanes.0.Image": "sheet.png",
    "ReferencePlanes.0.KeepAspect": "0",
    "ReferencePlanes.0.Mirror": "1",
    "ReferencePlanes.0.Offset": "5.0000,-6.0000",
    "ReferencePlanes.0.Opacity": "0.4000",
    "ReferencePlanes.0.Region": "1.0000,2.0000,30.0000,40.0000",
    "ReferencePlanes.0.Shown": "0",
    "ReferencePlanes.0.Size": "120.0000,140.0000",
    "ReferencePlanes.0.Turns": "2",
    "ReferencePlanes.0.View": "Left",
}

# Every command gets a binding it does not have by default.
HOTKEY_BINDING = "Ctrl+Shift+F12"


def read_ini(path):
    """`Section.Key` -> value, in file order."""
    out = {}
    section = ""
    with open(path, encoding="utf-8-sig") as f:
        for line in f:
            line = line.strip()
            if not line or line[0] in ";#":
                continue
            if line[0] == "[" and line[-1] == "]":
                section = line[1:-1]
                continue
            if "=" in line:
                key, value = line.split("=", 1)
                out[(section + "." if section else "") + key.strip()] = value.strip()
    return out


def write_ini(path, values):
    sections = {}
    for full, value in values.items():
        section, key = full.rsplit(".", 1) if "." in full else ("", full)
        sections.setdefault(section, []).append((key, value))
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for section in sorted(sections):
            f.write("[%s]\n" % section)
            for key, value in sorted(sections[section]):
                f.write("%s=%s\n" % (key, value))
            f.write("\n")


def hotkey_names():
    text = open(os.path.join(REPO, "tools", "editor", "ui", "hotkeys.cpp"), encoding="utf-8").read()
    return re.findall(r'\{H::\w+,\s*"(\w+)"', text)


def off(full, value):
    """@p value moved off its default, in the spelling its writer uses."""
    if full in AT_DEFAULT:
        return AT_DEFAULT[full]
    if full in OFF:
        return OFF[full]
    if value in ("0", "1"):
        return "1" if value == "0" else "0"
    if re.fullmatch(r"-?\d+", value):
        return str(int(value) + 1)
    m = re.fullmatch(r"(-?\d+)\.(\d+)", value)
    if m:
        decimals = len(m.group(2))
        return "%.*f" % (decimals, float(value) + 0.5)
    m = re.fullmatch(r"0x([0-9A-Fa-f]+)", value)
    if m:
        return "0x%0*X" % (len(m.group(1)), int(m.group(1), 16) ^ 0x10101)
    if value == "":
        return "x"
    return value + "x"


def run(viewer, out):
    proc = subprocess.run([viewer, "--settings-round-trip", out], capture_output=True, text=True,
                          encoding="utf-8", errors="replace", timeout=600)
    if proc.returncode != 0 or not os.path.exists(out):
        sys.stderr.write(proc.stdout + proc.stderr)
        raise SystemExit("the viewer exited %d" % proc.returncode)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("viewer")
    ap.add_argument("--out", required=True)
    ap.add_argument("--fixed", help="the file off its defaults to load, kept between runs")
    args = ap.parse_args()

    viewer = os.path.abspath(args.viewer)
    beside = os.path.join(os.path.dirname(viewer), "WhiteoutFlakes.ini")
    if os.path.exists(beside):
        raise SystemExit("%s exists: move it aside first" % beside)
    os.makedirs(args.out, exist_ok=True)

    defaults_path = os.path.join(args.out, "defaults.ini")
    run(viewer, defaults_path)
    if os.path.exists(beside):
        os.remove(beside)
        print("note: the viewer wrote a settings file beside itself with none there; removed")
    defaults = read_ini(defaults_path)

    off_path = os.path.join(args.out, "off.ini")
    new_keys = []
    if args.fixed and os.path.exists(args.fixed):
        shutil.copyfile(args.fixed, off_path)
        offset = read_ini(off_path)
        new_keys = [k for k in defaults if k not in offset]
    else:
        offset = {k: off(k, v) for k, v in defaults.items()}
        offset.update(ADDED)
        for name in hotkey_names():
            offset["Hotkeys." + name] = HOTKEY_BINDING
        write_ini(off_path, offset)
        if args.fixed:
            shutil.copyfile(off_path, args.fixed)

    written_path = os.path.join(args.out, "written.ini")
    shutil.copyfile(off_path, beside)
    try:
        run(viewer, written_path)
        untouched = read_ini(beside) == offset
    finally:
        os.remove(beside)
    written = read_ini(written_path)

    failures = []
    for key, value in offset.items():
        if key not in written:
            failures.append("%s: not written (was %s)" % (key, value))
        elif written[key] != value:
            failures.append("%s: read %s, written %s (default %s)" % (key, value, written[key],
                                                                      defaults.get(key, "-")))
    for key in written:
        if key not in offset:
            failures.append("%s: written, not in the file (%s)" % (key, written[key]))
    for key in new_keys:
        failures.append("%s: a key the fixed file does not have (default %s)" % (key, defaults[key]))
    if not untouched:
        failures.append("the settings file beside the viewer was written")
    for line in failures:
        print("FAIL " + line)
    print("%d key(s), %d failed" % (len(offset), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
