# Downloading, Installing, and Building Geeqie

## Downloading

Geeqie is available:

* as a package for Linux and BSD systems (See the [project web page](https://www.geeqie.org#download)).

* as a [flatpak](https://flathub.org/apps/details/org.geeqie.Geeqie) from the [Flathub site](https://flathub.org/home).

* as an [AppImage](https://github.com/BestImageViewer/geeqie/releases) - x86_64 and arm64 (Generated from the latest sources).

* as a [Homebrew](https://formulae.brew.sh/formula/geeqie) or [MacPorts](https://ports.macports.org/port/geeqie) package for macOS.

* as a [Snap](https://snapcraft.io/geeqie) (x86_64 only) from the  [Snapcraft site](https://snapcraft.io) ([Edge channel](https://snapcraft.io/docs/channels)).

* with the [native Windows installer](#windows) for 64-bit Windows (pre-release).

## AppImages

Download an AppImage from the [Geeqie releases page](https://github.com/BestImageViewer/geeqie/releases). The [Continuous Build release](https://github.com/BestImageViewer/geeqie/releases/tag/continuous) is updated automatically from the latest sources. Choose the full or minimal variant for your architecture; the minimal variant supports fewer image formats and features. An x86_64 debug variant is also available for investigating problems.

Store the AppImage in a directory you own, such as `$HOME/Applications`. Make it executable, then run it directly:

```sh
mkdir -p "$HOME/Applications"
mv "$HOME/Downloads/Geeqie-latest-x86_64.AppImage" "$HOME/Applications/"
chmod +x "$HOME/Applications/Geeqie-latest-x86_64.AppImage"
"$HOME/Applications/Geeqie-latest-x86_64.AppImage"
```

Adjust the filename for the minimal, debug, or ARM version.

### Desktop integration and management

Use one of these optional tools to manage AppImages and add Geeqie to your desktop application menu:

* [Gear Lever](https://github.com/mijorus/gearlever) provides an interface for organizing AppImages in a chosen directory, creating application-menu entries, managing updates, and retaining older versions.
* [AppImageLauncher](https://github.com/TheAssassin/AppImageLauncher) offers integration when you open an AppImage, with desktop-launcher actions for updating and removing integrated applications.

Follow the chosen project's installation instructions for your distribution. These tools manage the AppImage file and its desktop integration; Geeqie itself does not install or update them.

Keep older AppImages separately if you need to return to an earlier build. Existing AppImages downloaded by the former Geeqie downloader can be opened directly or imported into your chosen manager.

### Updating

Continuous Build AppImages contain update information. You can update them using [AppImageUpdate](https://github.com/AppImageCommunity/AppImageUpdate), or its command-line tool, `appimageupdatetool`. These are separate tools; Geeqie does not update itself automatically.

Close Geeqie before updating. In AppImageUpdate, select your existing Geeqie AppImage and start the update. With `appimageupdatetool` installed, the equivalent command is:

```sh
appimageupdatetool "$HOME/Applications/Geeqie-latest-x86_64.AppImage"
```

The updater uses the information embedded in the AppImage to find the latest Continuous Build of the same variant and architecture. It downloads only the changed portions where possible. The directory containing the AppImage must be writable. Gear Lever and AppImageLauncher also provide update facilities; consult their documentation for setup and supported update sources.

Alternatively, download a new AppImage and replace the old file. Numbered release AppImages do not contain Continuous Build update information; to update those, download the desired release manually.

### Extraction and command-line use

If you need an extracted copy, run the AppImage with `--appimage-extract` from a separate directory and launch its `squashfs-root/AppRun` file. Updating the original AppImage does not update an extracted copy; extract the updated file into a fresh directory and update any launcher that points to the old extraction.

For a command on your `PATH`, create the user executable directory:

```sh
mkdir -p "$HOME/.local/bin"
```

Save this wrapper as `$HOME/.local/bin/geeqie-appimage`:

```sh
#!/bin/sh
exec "$HOME/Applications/Geeqie-latest-x86_64.AppImage" "$@"
```

Make the wrapper executable and ensure `$HOME/.local/bin` is on your `PATH`:

```sh
chmod +x "$HOME/.local/bin/geeqie-appimage"
```

Update the wrapper if a manager moves or renames the AppImage. A wrapper for an extracted copy should execute the absolute path to `squashfs-root/AppRun`.

Bash completion is installed separately from desktop integration and does not require extracting the AppImage. The current bundled completion script registers the command name `geeqie`. See [Bash Completion in the manual](https://www.geeqie.org/help/GuideReferenceCommandLine.html#BashCompletionAppImage) for the completion script and launcher naming requirements.

AppImages also support [portable mode](https://docs.appimage.org/user-guide/portable-mode.html).

**Note:**

Geeqie AppImage requires `glibc >=2.42`. Ubuntu 24.04 is not compatible.

## Snaps

Snaps run in a sandboxed environment which prohibits access to, amongst other areas, hidden folders in the `$HOME` folder.

If you have already run Geeqie with some other installation type and now want to migrate to a Snap, some significant data will not be available. That data is in:

```sh
$HOME/.config/geeqie (Configuration files)
$HOME/.local/share/geeqie (Collections and local Metadata)
```

You may copy this data to the sandboxed area used by Geeqie by running these commands:

```sh
cp -avr "$HOME/.config/geeqie/." "$HOME/snap/geeqie/common/.config/geeqie/"
cp -avr "$HOME/.local/share/geeqie/." "$HOME/snap/geeqie/common/.local/share/geeqie/"
```

Thumbnails and similarity data will also not be available. You must regenerate them or copy them manually from whichever folder they are stored in to a folder under:

```sh
$HOME/snap/geeqie/common/.cache
```

## Bash completion

Native and Snap packages provide a Bash completion script. Flatpak and AppImage
users can export the same script with `--bash-completion=COMMAND` and install it
for a named host launcher. See the [setup instructions in the manual](https://www.geeqie.org/help/GuideReferenceCommandLine.html#BashCompletion).
The host needs the `bash-completion` package. Regenerate exported scripts after
upgrading Geeqie.

## Project branches

The master branch contains the latest commits and is continually updated.

To find the latest release branch, use:

```sh
git tag --sort=-v:refname | head -n1
```

After cloning Geeqie, switch to the latest release branch by, e.g.:

```sh
git checkout v2.9
```

## System requirements for compiling

* **System:** Linux or a compatible Unix-like environment
* **Compiler:** C compiler and C++ compiler supporting C++17
* **Build tools:** Meson ≥1.3.2, Ninja, pkg-config/pkgconf
* **GTK:** GTK4 ≥4.18, including development headers
* **GLib:** ≥2.66, including GIO Unix support and development headers
* **Pango:** ≥1.46, including development headers
* **Supporting tools:** Python 3 for Meson, gettext, standard shell utilities

These are the versions declared in meson.build. GTK and other dependencies may impose higher minimum versions on their own dependencies.

The master branch uses GTK4. GTK2 and GTK3 are not supported by this branch.
The optional map pane uses libshumate; libchamplain, Clutter and clutter-gtk are
not required.

### Optional libraries

The following are upstream library names, not distribution package names.
Install their development headers and pkg-config files to enable the features
you need. A dash means Geeqie's Meson configuration specifies no minimum
version; the library's own requirements still apply.

| Feature | Upstream library | Minimum version | Meson option |
| --- | --- | --- | --- |
| Archive browsing | libarchive | 3.4.0 | `archive` |
| Color management | Little CMS 2 | 2.0 | `cms` |
| DjVu images | DjVuLibre (`ddjvuapi`) | 2.5.27 | `djvu` |
| EXIF/IPTC/XMP metadata editing | Exiv2 | 0.18 | `exiv2` |
| OpenEXR images | OpenEXR and Imath | 3.0.0 each | `exr` |
| FITS images | CFITSIO | — | `fits` |
| GPS map pane | libshumate (`shumate-1.0`) | 1.5.0 | `gps_map` |
| HEIF/HEIC/AVIF images | libheif | 1.3.2 | `heif` |
| JPEG 2000 images | OpenJPEG (`libopenjp2`) | 2.3.0 | `j2k` |
| Dedicated JPEG decoding | libjpeg-compatible library, such as libjpeg-turbo | — | `jpeg` |
| JPEG XL images | libjxl | 0.3.7 | `jpegxl` |
| Embedded RAW previews | LibRaw | 0.20 | `libraw` |
| Lua scripting | Lua | 5.3 | `lua` |
| PDF images | Poppler GLib | 0.62 | `pdf` |
| Spelling checks | libspelling (`libspelling-1`) | — | `spell` |
| Dedicated TIFF decoding | libtiff | — | `tiff` |
| Video GPS metadata | Exiv2, FFmpeg libavformat and libavutil | Exiv2 0.18; no FFmpeg minimum specified | `videometadata` |
| Video thumbnails | FFmpegthumbnailer | 2.1.0 | `videothumbnailer` |
| WebP images and animation | libwebp and libwebpdemux | 0.6.1 each | `webp` |

Additional image formats can be supplied by GdkPixbuf loaders on your system.
The `npy` option enables NumPy image support without an additional library.

### Local HTML help

Release tarballs produced with the current release tooling include ready-to-install
manuals for builds with and without Lua. Meson selects the matching manual.
For a Git checkout or an older tarball without prebuilt manuals, install
`yelp-tools` before running Meson. Doxygen adds local Lua API pages; when
it is unavailable or disabled, Lua builds link to the online API instead.
Use `-Ddoxygen=enabled` to require local API generation. The HTML
manual is enabled by default. Packagers should include the installed
`share/doc/geeqie/html` directory. If a local page is missing, Geeqie opens
the corresponding page on www.geeqie.org.

For development or CI builds, `-Dyelp_build=disabled` skips HTML help.
With `-Ddoxygen=disabled`, a Lua build from Git links to the online API.
Pandoc (`pandoc`) is optional for the HTML README.
PDF help (`help_pdf`) uses Apache FOP, libxslt's
`xsltproc`, and DocBook XSL stylesheets. FOP generates the sidebar bookmarks
directly from section anchors, without assuming a fixed number of front-matter pages.
These tools are not needed to compile the viewer. Unit tests (`unit_tests`)
use GoogleTest and GoogleMock, with a Meson subproject fallback; see [TESTING.md](TESTING.md).

### PDF manual

Building the PDF manual (`help_pdf`) is separate from displaying PDF images
(`pdf`). The manual requires all the tools listed above and the DocBook XSL-FO
stylesheet `fo/docbook.xsl`. Meson checks this default location:

```text
/usr/share/xml/docbook/stylesheet/docbook-xsl/fo/docbook.xsl
```

The stylesheets are supplied by
[`docbook-xsl` on Debian](https://packages.debian.org/sid/docbook-xsl) and
[`docbook-style-xsl` on Fedora](https://packages.fedoraproject.org/pkgs/docbook-style-xsl/docbook-style-xsl/).
If your distribution installs them elsewhere, specify the absolute path to its
`fo/docbook.xsl` file:

```sh
meson configure build -Dhelp_pdf=enabled \
    -Dhelp_pdf_stylesheet=/path/to/docbook-xsl/fo/docbook.xsl
ninja -C build
```

With `help_pdf=auto` (the default), missing dependencies disable PDF manual
generation; Meson lists the missing programs and stylesheet in its output and
configuration summary. With `help_pdf=enabled`, missing dependencies cause
configuration to fail with their names and the stylesheet path. With
`help_pdf=disabled`, these checks are skipped.

### Distribution examples

Package names vary between distributions. The Debian-based installation script
can list the packages it uses:

```sh
wget https://raw.githubusercontent.com/BestImageViewer/geeqie/master/tools/geeqie-install-debian.sh
chmod +x geeqie-install-debian.sh
./geeqie-install-debian.sh --list
```

Use the upstream library table above when installing dependencies on other
systems. The script's package list is a distribution-specific example.

## Installation scripts

Geeqie is stable and you may compile the latest version from sources.

There are two scripts which will download and compile the sources for you.

The first script will install Geeqie to a defined location, and will run under any system. However, it is left to you to make sure dependencies are fulfilled.
To get the script, from the command line type:

```sh
wget https://raw.githubusercontent.com/pixlsus/Scripts/master/build-geeqie
chmod +x build-geeqie
```

The second script will run only on Debian-based system, but will fulfil all dependencies and also give you the opportunity to include additional pixbuf loaders and other useful programs.
To get the script, from the command line type:

```sh
wget https://raw.githubusercontent.com/BestImageViewer/geeqie/master/tools/geeqie-install-debian.sh
chmod +x geeqie-install-debian.sh
```

If you wish to compile the sources yourself you may download the latest version (if you have installed git) from here:

`git clone http://git.geeqie.org/git/geeqie.git`

## Compiling and Installing

Configure and compile as your normal user:

```sh
meson setup build
ninja -C build
```

Run directly from the build directory:

```sh
./build/src/geeqie
```

### Build options

List the available options and their current values:

```sh
meson configure build
```

Optional library features default to `auto`:

* `auto`: enable the feature if its dependencies are found; otherwise configure without it.
* `enabled`: require the dependencies; configuration fails if a required library is missing or too old.
* `disabled`: omit the feature and skip its dependency checks.

For example, require PDF support and omit WebP support:

```sh
meson configure build -Dpdf=enabled -Dwebp=disabled
ninja -C build
```

Check Meson's configuration summary for the features actually enabled. PDF
manual generation (`help_pdf`) also treats `enabled` as a strict requirement. Some
documentation and debugging options use additional availability checks rather
than treating `enabled` as a strict requirement. Boolean options take `true`
or `false`, rather than these feature values.

Re-run configuration and display the summary:

```sh
meson setup --reconfigure build
```

### Install for your user

Use a separate build directory configured with a user-owned prefix. This
requires no administrator privileges:

```sh
meson setup build-user --prefix="$HOME/.local"
ninja -C build-user
meson install -C build-user --no-rebuild
```

The executable is installed as `$HOME/.local/bin/geeqie`. Add `$HOME/.local/bin`
to your `PATH` if it is not already present.

### Install system-wide

The default prefix is `/usr/local`. Installing there usually requires
administrator privileges. After compiling as your normal user, install with
your system's privilege mechanism, for example:

```sh
sudo meson install -C build --no-rebuild
```

The `--no-rebuild` option keeps compilation separate from the privileged
installation step. A writable custom prefix does not require `sudo`.

### Update or uninstall

Keep the source checkout and build directory if you want to update or uninstall
this installation. To update a Git checkout, download changes and rebuild as
your normal user:

```sh
git pull
ninja -C build
```

Then repeat the appropriate installation command above. For a user installation,
use `build-user` instead of `build` when rebuilding.

To uninstall, use the same build directory and privileges used for installation:

```sh
ninja -C build-user uninstall
```

Or, for the default system-wide installation:

```sh
sudo ninja -C build uninstall
```

Uninstalling leaves your personal configuration, history, and collections intact.

## Windows

Download the 64-bit Windows installer from the
[continuous pre-release](https://github.com/BestImageViewer/geeqie/releases/tag/continuous).

See the [Windows guide](https://github.com/BestImageViewer/geeqie/blob/master/doc/windows-port.md) for installation details,
MSYS2 UCRT64 build instructions and current limitations.
