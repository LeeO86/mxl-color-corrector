#!/usr/bin/env python3
"""Writes THIRD_PARTY_LICENSES.md: the software inside the image, with its licence texts.

  scripts/third_party_licenses.py [--build build] [--check]

Needs a CMake build directory (the fetched sources) and web/node_modules. The versions come from
CMakeLists.txt and web/package-lock.json. --check only compares, exit 1 when the file is not up to date.
"""

import argparse
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TARGET = ROOT / "THIRD_PARTY_LICENSES.md"


def fetched(build, name):
    """The source directory CMake used: FETCHCONTENT_SOURCE_DIR_<NAME>, or _deps in the build directory."""
    override = re.search(rf"^FETCHCONTENT_SOURCE_DIR_{name.upper()}:PATH=(.+)$", (build / "CMakeCache.txt").read_text(), re.M)
    return pathlib.Path(override.group(1)) if override else build / "_deps" / f"{name}-src"


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--build", type=pathlib.Path, default=ROOT / "build")
    args.add_argument("--check", action="store_true")
    args = args.parse_args()

    cmake = (ROOT / "CMakeLists.txt").read_text()
    tag = lambda name: re.search(rf"FetchContent_Declare\({name}\s.*?GIT_TAG (\S+)", cmake, re.S).group(1)
    stb = (ROOT / "third_party/stb/stb_image_write.h").read_text()
    vue = json.loads((ROOT / "web/package-lock.json").read_text())["packages"]["node_modules/vue"]["version"]
    parts = [
        ("MXL", re.search(r"set\(MXL_TAG (\w+)\)", cmake).group(1), "Apache-2.0", "https://github.com/dmf-mxl/mxl", (fetched(args.build, "mxl_src") / "LICENSE.txt").read_text()),
        ("{fmt}", tag("fmt"), "MIT", "https://github.com/fmtlib/fmt", (fetched(args.build, "fmt") / "LICENSE").read_text()),
        ("spdlog", tag("spdlog"), "MIT", "https://github.com/gabime/spdlog", (fetched(args.build, "spdlog") / "LICENSE").read_text()),
        ("stduuid", tag("stduuid"), "MIT", "https://github.com/mariusbancila/stduuid", (fetched(args.build, "stduuid") / "LICENSE").read_text()),
        ("PicoJSON", re.search(r"picojson/archive/refs/tags/(\S+)\.tar\.gz", cmake).group(1), "BSD-2-Clause", "https://github.com/kazuho/picojson", (fetched(args.build, "picojson") / "LICENSE").read_text()),
        ("stb_image_write", re.search(r"stb_image_write - (v\S+)", stb).group(1), "MIT or public domain", "https://github.com/nothings/stb", re.search(r"This software is available under 2 licenses.*?(?=-+\n\*/)", stb, re.S).group(0)),
        ("Vue", "v" + vue, "MIT", "https://github.com/vuejs/core", (ROOT / "web/node_modules/vue/LICENSE").read_text()),
    ]
    out = [
        "# Third-party licences",
        "",
        "Software of others inside the image `ghcr.io/leeo86/mxl-color-corrector`. Made by `scripts/third_party_licenses.py`, do not edit.",
        "The image has this file in `/usr/share/doc/mxl-color-corrector/`.",
        "",
        "| Name | Version | Licence | Source |",
        "| --- | --- | --- | --- |",
        *(f"| {name} | `{version}` | {licence} | {source} |" for name, version, licence, source, _ in parts),
        "",
        "The image is built on `ubuntu:24.04`. The licences of its packages (such as the GNU C and C++ libraries) are in the image under `/usr/share/doc/<package>/copyright`.",
        "",
        "doctest (MIT) is in the repository for the unit tests and is not in the image.",
    ]
    for name, version, _, _, text in parts:
        lines = [line.rstrip() for line in text.strip("\n").splitlines()]
        out += ["", f"## {name} {version}", "", "```text", *lines, "```"]
    document = "\n".join(out) + "\n"
    if not args.check:
        TARGET.write_text(document)
    elif not TARGET.exists() or TARGET.read_text() != document:
        sys.exit("THIRD_PARTY_LICENSES.md is not up to date: run scripts/third_party_licenses.py")


if __name__ == "__main__":
    main()
