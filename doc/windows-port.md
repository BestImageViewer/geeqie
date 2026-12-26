# Experimental Windows port

<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

The shared source tree contains initial Windows portability work, guarded where
platform-specific implementations are needed. Native Windows builds remain
experimental; additional compiler errors and unsupported operations are expected.

## Shared development workflow

Use the same GitHub repository and development branch on Linux and Windows.
Commit and push changes from one computer, then pull them on the other. Keep
build directories separate and untracked. Windows-specific fixes should retain
the existing Unix implementation behind platform guards.

For the first shared checkout, preserve the old Windows working copy and clone
the updated repository into a new local directory. This avoids carrying forward
executable-bit changes and missing symlinks from the earlier porting checkout.
On Windows, `git config core.fileMode false` disables executable-bit tracking for
that checkout; do not apply it globally to Unix checkouts. Keep any remaining
experiments in the old working copy until they have been reviewed and committed.

## First build attempt

Use the MSYS2 **MinGW64** terminal. Keep the compiler, Python, Meson, Ninja,
pkg-config, GTK4, gettext, and image libraries in the same MinGW64 environment.
Geeqie currently requires GTK4 4.18 or later. The MSYS2 shell and its standard
Unix utilities are also required for build-time scripts.

Keep the checkout and build directory on the Windows computer's local disk.
Configure a separate build directory with optional features disabled, except
for the JPEG decoder:

```sh
meson setup build-win --backend=ninja --buildtype=debug \
  -Dauto_features=disabled -Djpeg=enabled -Dunit_tests=disabled
meson compile -C build-win
```

If configuration or compilation fails, retain the complete output, starting with
the first error. Configuration details are also recorded in
`build-win/meson-logs/meson-log.txt`. Do not attempt installation or standalone
packaging until the program builds and runs from the MinGW64 terminal.

## Initial platform boundaries

- GIO is required on every platform; GIO Unix mount support is required only on
  Unix builds.
- The Unix `-rdynamic` linker option is checked for support and omitted on Windows.
- Mandatory version, author, and translation scripts run through an explicit
  shell. Shell scripts retain LF line endings in Windows checkouts.
- Windows records unhandled exceptions and SIGABRT in the user cache under
  `geeqie/crashes`. Reports include the latest settings snapshot and recent
  actions. Geeqie offers completed reports on the next launch and removes the
  unused report on normal exit. Geeqie also saves settings and
  recent actions while running so a forced exit leaves diagnostics even if
  Windows bypasses the exception handler.
- External image preview commands report an unsupported-operation error on
  Windows. Their Unix process-group cancellation has not been ported.
- Recursive file operations are rejected on Windows until native checks for
  volume boundaries and reparse points are implemented. The Unix mount checks
  remain enabled.

Further work includes Unix filesystem calls and headers, drive and UNC paths,
Unicode filenames, process launching, desktop integration, runtime data paths,
and packaging GTK and image-library dependencies. Some plugins still require additional
Windows tools and testing.

The initial Linux validation checks that the Unix implementations still build
and pass their focused tests. It does not establish Windows build compatibility.

## Windows plugins

After a native build, stage the plugin scripts and translated definitions next
to the build tree. Run these commands from the checkout in a Windows shell
with the native MSYS2 Python, Meson, Ninja and objdump on PATH.

```powershell
ninja -C build-win
python packaging/windows-plugins.py build-win --msys C:/msys64
build-win/src/geeqie.exe
```

Repeat staging after changing a script or desktop definition. Omit `--msys`
to stage just the plugin files. New profiles prefer `runtime/usr/bin/sh.exe`
under the installation prefix, then the standard MSYS2 installation or a
shell on PATH. Existing profiles retain their saved shell. If the saved path
is obsolete, close Geeqie and update `shell.path` in
`%LOCALAPPDATA%/geeqie/geeqierc.xml` to the absolute path of the chosen
`sh.exe`, with `shell.options` set to `-c`.

For an installer, generate the plugin payload separately.

```powershell
python packaging/windows-plugins.py build-win --msys C:/msys64 --zip build-win/geeqie-windows-plugins.zip
```

Extract the ZIP at the Geeqie installation root, alongside `bin/`. It contains
the Meson plugin files and, with `--msys`, a shell, common utilities and their
MSYS DLLs. The application, GTK and optional image, camera and dialog tools
must be packaged separately. Include the corresponding third-party notices
and source materials before distributing a runtime. The Windows build omits
Resize because its downsize helper requires separate redistribution permission.

User definitions in `%LOCALAPPDATA%/geeqie/applications` take priority over
`share/geeqie/applications`. Scripts go in `lib/geeqie`. Windows uses a
semicolon between entries in `XDG_DATA_DIRS`. A desktop file can declare
`X-Geeqie-Windows-Requires=zenity;exiv2|exiftool;` to require Zenity and
either metadata tool. Geeqie hides entries with unavailable prerequisites.
Use `magick` for Convert Image since Windows supplies an unrelated
`convert.exe`.
