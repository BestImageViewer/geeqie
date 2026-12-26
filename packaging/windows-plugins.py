#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Stage Windows plugins in a Meson build or generate a plugin installation ZIP."""

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
from zipfile import ZIP_DEFLATED, ZipFile


def plugin_files(build):
    """Follow Meson's install destinations, including translated desktop files."""
    info = build / "meson-info"
    options = json.loads((info / "intro-buildoptions.json").read_text(encoding="utf-8"))
    prefix = Path(next(item["value"] for item in options if item["name"] == "prefix"))
    installed = json.loads((info / "intro-installed.json").read_text(encoding="utf-8"))
    roots = (Path(__file__).resolve().parents[1] / "data/plugins", build / "data/plugins")
    for name, destination in installed.items():
        source = Path(name)
        if any(source.is_relative_to(root) for root in roots):
            yield source, Path(destination).relative_to(prefix)


def runtime_files(msys):
    """Include the shell, common script utilities and their MSYS DLL imports."""
    yield Path(__file__).with_name("windows-fstab"), Path("runtime/etc/fstab")
    directory = msys / "usr/bin"
    commands = ("sh awk basename cat cp cut date dirname find grep head ln mkdir mkfifo "
                "mktemp mv ps readlink rm sed shuf sleep sort tail touch tr uniq wc")
    pending = {directory / (command + ".exe") for command in commands.split()}
    seen = set()
    while pending:
        source = pending.pop()
        if source in seen:
            continue
        seen.add(source)
        yield source, Path("runtime/usr/bin") / source.name
        imports = subprocess.check_output(["objdump", "-p", str(source)])
        for name in re.findall(rb"DLL Name:\s*([\w.+-]+\.dll)", imports, re.I):
            dll = directory / name.decode("ascii")
            if dll.is_file():
                pending.add(dll)
            elif dll.name.lower().startswith("msys-"):
                raise FileNotFoundError(dll)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--msys", type=Path, help="bundle the runtime from this MSYS2 root")
    parser.add_argument("--zip", type=Path, help="write an installer payload instead of staging locally")
    args = parser.parse_args()
    build = args.build.resolve()
    files = list(plugin_files(build))
    if not any(source.suffix == ".desktop" and source.parent.name != "plugins" for source, _ in files):
        parser.error("no plugin definitions found in the Meson install plan")
    if args.msys:
        files.extend(runtime_files(args.msys))
    for source, relative in files:
        if not source.is_file() or ".." in relative.parts:
            parser.error(f"invalid or missing input {source} for {relative}")
    if args.zip:
        with ZipFile(args.zip, "w", ZIP_DEFLATED) as archive:
            for source, relative in files:
                archive.write(source, relative.as_posix())
    else:
        for source, relative in files:
            target = build / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
    print(f"Staged {len(files)} files in {args.zip or build}")


if __name__ == "__main__":
    main()
