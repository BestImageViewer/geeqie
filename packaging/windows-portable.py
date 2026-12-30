#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the Geeqie Inno Setup installer from a native MSYS2 UCRT64 Meson build."""

import argparse
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
README = """Start Geeqie from the Start menu. Settings are stored in your Windows profile.
Plugins that call external programs may require additional software.
See COPYING, share/doc/geeqie and the licenses under share and runtime/usr/share.
"""


def add_tree(files, source, destination):
    if source.is_dir():
        for item in source.rglob("*"):
            if item.is_file():
                files[destination / item.relative_to(source)] = item
    elif source.is_file():
        files[destination] = source
    else:
        raise FileNotFoundError(source)


def build_has_lua(build):
    config = (build / "config.h").read_text(encoding="utf-8")
    return bool(re.search(r"^#define\s+HAVE_LUA\s+1\b", config, re.MULTILINE))


def find_html_help(build, source=ROOT):
    with_lua = build_has_lua(build)
    variant = "html" if with_lua else "html-no-lua"
    # Match Meson's preference for the release archive's prebuilt manual.
    for directory in (source / "doc/prebuilt" / variant, build / "doc" / variant):
        guide = directory / "GuideIndex.html"
        if guide.is_file() and guide.stat().st_size:
            return directory
    raise ValueError(f"Missing {variant} manual; supply --html-help DIRECTORY")


def add_html_help(files, source, with_lua):
    destination = Path("share/doc/geeqie/html")
    guide = source / "GuideIndex.html"
    if not guide.is_file() or not guide.stat().st_size:
        raise ValueError(f"Missing HTML manual: {guide}")
    lua_pages = [source / name for name in ("GuideReferenceLua.html", "GuideReferenceLuaAPI.html")]
    if with_lua:
        if not all(page.is_file() and page.stat().st_size for page in lua_pages):
            raise ValueError("The supplied HTML manual does not include Lua help")
    elif any(page.exists() for page in lua_pages) or (source / "lua-api").exists():
        raise ValueError("The supplied HTML manual includes Lua help for a build without Lua")
    add_tree(files, source, destination)
    # Use a regular file for the Help menu entry point on Windows.
    files[destination / "index.html"] = guide


def application_files(build):
    info = build / "meson-info"
    host = json.loads((info / "intro-machines.json").read_bytes())["host"]
    if host["system"] != "windows" or host["cpu_family"] != "x86_64":
        raise ValueError("expected a native x86_64 Windows build")
    options = json.loads((info / "intro-buildoptions.json").read_bytes())
    prefix = Path(next(item["value"] for item in options if item["name"] == "prefix"))
    installed = json.loads((info / "intro-installed.json").read_bytes())
    files = {Path("COPYING"): ROOT / "COPYING"}
    for source, destination in installed.items():
        add_tree(files, Path(source), Path(destination).relative_to(prefix))
    if Path("bin/geeqie.exe") not in files:
        raise ValueError("expected bin/geeqie.exe in the Meson install plan")
    return files


def add_gtk(files, prefix):
    # GLib starts these helpers at runtime for remote commands and plugin processes.
    for helper in ("gdbus.exe", "gspawn-win64-helper.exe", "gspawn-win64-helper-console.exe"):
        add_tree(files, prefix / "bin" / helper, Path("bin") / helper)
    for directory in ("share/icons/Adwaita", "share/icons/AdwaitaLegacy",
                      "share/gtk-4.0/emoji", "etc/fonts"):
        add_tree(files, prefix / directory, Path(directory))
    for name in ("share/icons/hicolor/index.theme", "share/mime/mime.cache",
                 "share/glib-2.0/schemas/gschemas.compiled"):
        add_tree(files, prefix / name, Path(name))
    if (prefix / "share/poppler").is_dir():
        add_tree(files, prefix / "share/poppler", Path("share/poppler"))
    for domain in ("gtk40", "glib20", "gdk-pixbuf"):
        for catalog in prefix.glob(f"share/locale/*/LC_MESSAGES/{domain}.mo"):
            files[catalog.relative_to(prefix)] = catalog

    # These modules are loaded at runtime and are absent from the EXE import table.
    for directory, cache in (("lib/gdk-pixbuf-2.0/2.10.0", "loaders.cache"),
                             ("lib/gio/modules", "giomodule.cache")):
        modules = prefix / directory
        add_tree(files, modules / cache, Path(directory) / cache)
        for dll in modules.rglob("*.dll"):
            files[dll.relative_to(prefix)] = dll


def add_dependencies(files, prefix):
    system = Path(os.environ["SystemRoot"]) / "System32"
    pending = [source for source in files.values() if source.suffix.lower() in (".exe", ".dll")]
    seen = set()
    while pending:
        source = pending.pop()
        if source in seen:
            continue
        seen.add(source)
        output = subprocess.check_output([prefix / "bin/objdump.exe", "-p", source])
        for raw in re.findall(rb"DLL Name:\s*([\w.+-]+\.dll)", output, re.I):
            name = raw.decode("ascii")
            dll = prefix / "bin" / name
            if dll.is_file():
                files[Path("bin") / name] = dll
                pending.append(dll)
            elif not (name.lower().startswith(("api-ms-", "ext-ms-")) or (system / name).is_file()):
                raise FileNotFoundError(f"{source.name} requires {name}")


def add_notices(files, msys):
    """Match payload files to local pacman package versions and their notices."""
    inputs = {source.relative_to(msys).as_posix() for source in files.values()
              if source.is_relative_to(msys)}
    packages = []
    database = msys / "var/lib/pacman/local"
    if not database.is_dir():
        raise FileNotFoundError(database)
    for index in database.glob("*/files"):
        names = index.read_text(encoding="utf-8").splitlines()
        if inputs.isdisjoint(names):
            continue
        packages.append(index.parent.name)
        for name in names:
            if name.endswith("/") or "/share/licenses/" not in name:
                continue
            relative = Path(name)
            if relative.parts[0] == "ucrt64":
                files[relative.relative_to("ucrt64")] = msys / relative
            elif relative.parts[0] == "usr":
                files[Path("runtime") / relative] = msys / relative
    return "\n".join(sorted(packages)) + "\n"


def build_installer(build, files, packages):
    compiler = shutil.which("ISCC.exe")
    if not compiler:
        compiler = Path(os.environ["LOCALAPPDATA"]) / "Programs/Inno Setup 6/ISCC.exe"
        if not compiler.is_file():
            raise FileNotFoundError("Install Inno Setup 6 or add ISCC.exe to PATH")
    version = json.loads((build / "meson-info/intro-projectinfo.json").read_bytes())["version"]
    with TemporaryDirectory(dir=build) as staging:
        payload = Path(staging)
        for relative, source in files.items():
            if relative.anchor or ".." in relative.parts:
                raise ValueError(f"unsafe installation path {relative}")
            target = payload / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
        (payload / "README.txt").write_text(README, encoding="utf-8")
        (payload / "packages.txt").write_text(packages, encoding="utf-8")
        subprocess.run([compiler, "/Qp", f"/O{build}", f"/DAppVersion={version}",
                        f"/DPayload={payload}", ROOT / "packaging/windows-installer.iss"], check=True)
    output = build / "geeqie-windows-x86_64-setup.exe"
    print(f"Created {output} ({output.stat().st_size / 1048576:.1f} MiB)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    # Accept the previous command line for existing builds.
    parser.add_argument("--installer", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--msys", type=Path, default=Path("C:/msys64"))
    parser.add_argument("--html-help", type=Path, help="Directory containing the generated HTML manual")
    args = parser.parse_args()
    build = args.build.resolve()
    msys = args.msys.resolve()
    prefix = msys / "ucrt64"
    subprocess.run(["ninja", "-C", build], check=True)
    files = application_files(build)
    add_html_help(files, args.html_help or find_html_help(build), build_has_lua(build))
    add_gtk(files, prefix)
    add_dependencies(files, prefix)
    # The shell uses its own MSYS DLLs, isolated from the native UCRT64 DLLs.
    plugins = runpy.run_path(str(ROOT / "packaging/windows-plugins.py"))
    for source, destination in plugins["runtime_files"](msys):
        files[destination] = source
    packages = add_notices(files, msys)

    build_installer(build, files, packages)


if __name__ == "__main__":
    main()
