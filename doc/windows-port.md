# Geeqie for Windows (pre-release)

<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

Geeqie builds and runs natively on 64-bit Windows using MSYS2 UCRT64.
The Windows application and the Inno Setup installer have both been
built successfully.

## Build and run

Use the MSYS2 **UCRT64** terminal. Install the UCRT64 versions of the
C++ compiler, Python, Meson, Ninja, pkg-config, GTK 4.18 or later,
gettext, and the image libraries. Build scripts also use the MSYS2
shell and standard Unix utilities.

Keep the checkout and build directory on a local disk. From the checkout
root, configure a debug build, compile Geeqie, and start the application.

```sh
meson setup build --buildtype=debug -Dyelp_build=disabled -Dlua=disabled
ninja -C build
./build/src/geeqie.exe
```

For subsequent builds, run `ninja -C build`. To refresh the configuration
and version information after pulling changes, run
`meson setup --reconfigure build` before rebuilding. Meson records
configuration details in `build/meson-logs/meson-log.txt`.

## Shared development workflow

Use the same repository and branch on Linux and Windows. Keep separate,
untracked build directories for each checkout. If Windows reports
unwanted executable-bit changes, run `git config --local core.fileMode false`
in the Windows checkout. Preserve LF line endings in shell scripts.

## Windows behavior and limitations

- All builds require GIO. Only Unix builds require GIO Unix mount support.
- The Unix `-rdynamic` linker option is checked for support and omitted on Windows.
- Mandatory version, author, and translation scripts run through an explicit
  shell. Shell scripts retain LF line endings in Windows checkouts.
- Geeqie saves settings and recent actions under `geeqie/crashes` in the
  user cache. After an unexpected exit, the next launch offers a report
  preview and options to open or save it. Reports can include exception
  details for unhandled Windows exceptions and `SIGABRT`. If Windows
  bypasses the handler, only the last saved diagnostics may be available.
  Geeqie removes the unused report on normal exit.
- External image preview commands are unavailable because their cancellation
  mechanism depends on Unix process groups.
- Regular files can be moved to the Recycle Bin or Geeqie Trash. Recursive
  folder operations remain disabled pending native checks for volume
  boundaries and reparse points.

## Windows installer

The installer includes the HTML manual. CI builds it on Linux from the
same commit. For a local installer, run the following from the matching
checkout on a system with yelp-tools and copy the resulting manual
directory to `build/doc/html-no-lua` on Windows, or pass its location with
`--html-help DIRECTORY` if it is elsewhere. The installer script selects
`html` for Lua builds and `html-no-lua` for builds without Lua, preferring
the matching manual in `doc/prebuilt` when supplied by a release archive.
An explicit `--html-help` directory must match the build's Lua support too.

```sh
python3 build-aux/build-help.py manual --no-lua
```

Install Inno Setup 6 for the current user or add its compiler
(`ISCC.exe`) to PATH. From a UCRT64 terminal in the checkout, use a
configured native x86_64 build directory and run

```sh
python packaging/windows-portable.py build
```

For a different MSYS2 installation, append `--msys D:/msys64` and use
its UCRT64 terminal. The script runs Ninja, stages application files,
GTK data and modules, DLLs and the plugin shell runtime in a temporary
directory, then compiles `build/geeqie-windows-x86_64-setup.exe`.

By default, the installer places Geeqie in
`%LOCALAPPDATA%\Programs\Geeqie` for the current user. It adds a Start
menu shortcut and offers a desktop shortcut. File associations and user preferences
are left unchanged.

Before release, test on a Windows machine without MSYS2, including opening
images and running plugins. Some plugins need external tools. Review the
installed `packages.txt` and license files, and supply any missing notices
and corresponding source materials before redistributing.

## Windows plugins

The installer includes the plugin scripts, translated definitions, shell,
and common MSYS2 utilities. Some plugins also need external tools for image
conversion, camera access, or dialogs. The Windows build omits Resize
because its downsize helper requires separate redistribution permission.

To test plugins directly from the build directory, run these commands
from the checkout in UCRT64 with Python and objdump on PATH.

```sh
ninja -C build
python packaging/windows-plugins.py build --msys C:/msys64
./build/src/geeqie.exe
```

Repeat staging after changing a script or desktop definition. Omit `--msys`
to stage just the plugin files. New profiles prefer `runtime/usr/bin/sh.exe`
under the installation prefix, then the standard MSYS2 installation or a
shell on PATH. Existing profiles retain their saved shell. If the saved path
is obsolete, close Geeqie and update `shell.path` in
`%LOCALAPPDATA%/geeqie/geeqierc.xml` to the absolute path of the chosen
`sh.exe`, with `shell.options` set to `-c`.

User definitions in `%LOCALAPPDATA%/geeqie/applications` take priority over
`share/geeqie/applications`. Scripts go in `lib/geeqie`. Windows uses a
semicolon between entries in `XDG_DATA_DIRS`. A desktop file can declare
`X-Geeqie-Windows-Requires=zenity;exiv2|exiftool;` to require Zenity and
either metadata tool. Geeqie hides entries with unavailable prerequisites.
Use `magick` for Convert Image since Windows supplies an unrelated
`convert.exe`.
