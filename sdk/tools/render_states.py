#!/usr/bin/env python3
"""Keeps runtime/gpu/render_states_<build>.h equal to the RS_* keys of xdk/<build>/layout.toml.

    tools/render_states.py            rewrite the headers
    tools/render_states.py --check    exit 1 if a header differs from what its layout.toml gives (no files written)

A game gets the render state indices (gpu/state.h's kRs*) as XDK_ macros named for each key in its generated image_symbols.h, from the
layout.toml its config names. The headers written here carry the same macros for SDK code built without a game (checks, tools
that include state.h); gpu/render_states.h picks one by GREENLIGHT_STATE_XDK. A -1 in the toml is a state the XDK lacks: the
macro is 0xFFFFFFFF there, as the recompiler writes it.
"""
import pathlib
import sys
import tomllib

ROOT = pathlib.Path(__file__).resolve().parent.parent


def header(build, keys):
    out = [
        "#pragma once",
        f"// XDK {build} render state indices: GENERATED from xdk/{build}/layout.toml by tools/render_states.py, do not edit.",
        "// The same macros the recompiler writes to image_symbols.h from the toml (-1 there: absent, 0xFFFFFFFF here).",
    ]
    for name, value in keys:
        out.append(f"#define XDK_{name} 0x{value & 0xFFFFFFFF:X}")
    return "\n".join(out) + "\n"


def main():
    check = "--check" in sys.argv[1:]
    bad = 0
    for toml in sorted((ROOT / "xdk").glob("*/layout.toml")):
        build = toml.parent.name
        layout = tomllib.loads(toml.read_text())["layout"]
        keys = [(k, v) for k, v in layout.items() if k.startswith("RS_")]
        if not keys:
            continue
        path = ROOT / "runtime" / "gpu" / f"render_states_{build}.h"
        text = header(build, keys)
        if check:
            if not path.exists() or path.read_text() != text:
                print(f"FAIL  {path.relative_to(ROOT)} differs from xdk/{build}/layout.toml: run tools/render_states.py")
                bad = 1
            else:
                print(f"PASS  {path.relative_to(ROOT)} matches xdk/{build}/layout.toml ({len(keys)} keys)")
        else:
            path.write_text(text)
            print(f"wrote {path.relative_to(ROOT)} ({len(keys)} keys)")
    return bad


if __name__ == "__main__":
    sys.exit(main())
