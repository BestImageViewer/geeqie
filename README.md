# Geeqie

[![Build Status](https://github.com/BestImageViewer/geeqie/actions/workflows/check-build-actions.yml/badge.svg)](https://github.com/BestImageViewer/geeqie/actions/workflows/check-build-actions.yml)
[![AppImage Build Status](https://github.com/BestImageViewer/geeqie/actions/workflows/appimage-x86_64.yml/badge.svg)](https://github.com/BestImageViewer/geeqie/actions/workflows/appimage-x86_64.yml)
[![Windows Installer Build Status](https://github.com/BestImageViewer/geeqie/actions/workflows/windows-installer.yml/badge.svg)](https://github.com/BestImageViewer/geeqie/actions/workflows/windows-installer.yml)

Geeqie is a free, open-source image viewer and organizer for Linux, FreeBSD,
macOS and other Unix-like operating systems. A native 64-bit Windows version
is also available as a pre-release.

Browse folders without importing images into a database. Geeqie lets you
view RAW files, compare photos side by side, edit metadata, find duplicates
and search by location, keywords or visual similarity.

Geeqie is the successor to GQview.

## Releases

* [Latest stable release](https://github.com/BestImageViewer/geeqie/releases/latest)
* [Continuous build](https://github.com/BestImageViewer/geeqie/releases/tag/continuous)
  – pre-release builds, including the Windows installer.

For release notes, see the NEWS file in the installation folder or
[Geeqie News at GitHub](https://github.com/BestImageViewer/geeqie/blob/master/NEWS).

See also the [Geeqie ChangeLog](https://github.com/BestImageViewer/geeqie/commits/master/).

![Geeqie displaying a photo alongside a street map](https://raw.githubusercontent.com/BestImageViewer/geeqie-test-images/main/screenshots/Screenshot_2017-08-13_12-02-32_640x360.png)

## Features

Some features and plugins are unavailable in the Windows pre-release,
including recursive folder operations and the Resize plugin. See the
[Windows guide](https://github.com/BestImageViewer/geeqie/blob/master/doc/windows-port.md#windows-behavior-and-limitations) for details.

### Viewing and comparison

* Browse images with a single click. Automatic navigation to the next or previous folder is optional and disabled by default.
* View images full screen, play a slideshow or compare two or four images with synchronized zoom.
* Browse thumbnails in a grid or use Pan View to explore images by date or folder.
* Arrange docked or floating panels and customize the text and metadata displayed over images.
* Automatically rotate images using Exif orientation and apply embedded color profiles with a system or custom monitor profile.
* View stereoscopic JPS and MPO images as a single image, anaglyph, side-by-side pair, mirror pair or half-width side-by-side pair for 3D TVs.
* Preview video clips as thumbnails and play them in an external player.

Supported formats depend on the build configuration and installed libraries.
Geeqie can display images in ZIP and RAR archives and play animated GIF and WebP files.

#### Examples of supported file extensions

The following list includes all image, RAW, document and archive extensions defined in
[Geeqie’s default filters](https://github.com/BestImageViewer/geeqie/blob/master/src/filefilter.cc). Installed GdkPixbuf loaders
can add more formats.

* Images: APNG AVIF BMP CUR DDS EXR FIT FITS FTS GIF HEIC HEIF ICO JP2 JPE JPEG JPG JPS JXL MPO NPY ORA PBM PGM PNG PNM PPM PSD RAS SCR SVG TIF TIFF WEBP XBM XPM
* Camera RAW: 3FR ARW CR2 CR3 CRW DCR DNG ERF K25 KDC MEF MOS MRW NEF NRW ORF PEF R3D RAF RAW RW2 SR2 SRF SRW
* Documents: DJV DJVU PDF
* Archives: 7Z BZ2 CBR CBZ GZ LZA LZH RAR TAR TAR.BZ2 TAR.GZ TAR.XZ TBZ TGZ TXZ XZ ZIP
* Additional images (loader-dependent): ANI APM J2C J2K QIF QOI QTIF SVG.GZ SVGZ TARGA TGA WMF

### File management

* Organize images into collections and group related files such as JPEG, RAW and XMP files.
* Select multiple files to move, copy, delete, rename or drag and drop.
* Preview destinations and rename files automatically using a naming pattern when copying or moving them.
* Copy or move files to preset folders with one click and undo the operation if needed.
* Depending on the image format and installed tools, you can rotate images in 90-degree steps or flip them without losing quality. Open images in external editors such as GIMP and Inkscape.

### Metadata and maps

* Inspect Exif, IPTC and XMP metadata, color histograms, tags and ratings.
* Rate images and save custom tags and keywords in image files, sidecar files or directory metadata files.
* Apply metadata templates to multiple images, replacing, appending or clearing descriptions, headlines, copyright notices and other fields.
* Locate geotagged images on [OpenStreetMap](https://www.openstreetmap.org), see the camera direction when available and drag images onto the map to set coordinates.

### Searching

* Search by filename, size, age, dimensions, keywords, descriptions or visual similarity. Find geotagged images within a radius of a location.
* Find duplicates within a folder or across two folders by name, size, dimensions, content or visual similarity, even when images are rotated.

### Automation and plugins

* Control Geeqie remotely from other applications.
* Extend Geeqie with plugins and custom scripts using tools such as ImageMagick.
* Cache thumbnails and similarity data to speed up browsing and searches.

On Unix-like systems, run the following command to update the cache recursively
for a folder. You can schedule it with `cron` or `anacron`.

```sh
GQ_CACHE_MAINTENANCE=y geeqie --cache-maintenance=/path/to/images
```

## Documentation

* [User manual](https://www.geeqie.org/help/GuideIndex.html) ([PDF](https://www.geeqie.org/help-pdf/help.pdf))
* [Downloading, installing, and building](INSTALL.md)
* [Windows installation and development](https://github.com/BestImageViewer/geeqie/blob/master/doc/windows-port.md)
* [Testing](https://github.com/BestImageViewer/geeqie/blob/master/TESTING.md)
* [Coding style](https://github.com/BestImageViewer/geeqie/blob/master/CODING.md)
* [Developer notes](https://github.com/BestImageViewer/geeqie/blob/master/DEVELOPER-NOTES.md)
* [Translators](https://github.com/BestImageViewer/geeqie/blob/master/TRANSLATORS.md)
* [Code of conduct](https://github.com/BestImageViewer/geeqie/blob/master/CODE_OF_CONDUCT.md)

## Package and translation status

### Packages

[![Packaging status](https://repology.org/badge/tiny-repos/geeqie.svg)](https://repology.org/project/geeqie/versions)
[![latest packaged version(s)](https://repology.org/badge/latest-versions/geeqie.svg)](https://repology.org/project/geeqie/versions)

### Versions

![AppImage](https://img.shields.io/badge/AppImage-CI-blue)
![Arch](https://img.shields.io/archlinux/v/extra/x86_64/geeqie)
![Debian Stable](https://img.shields.io/debian/v/geeqie/trixie?label=debian%20stable)
![Debian Unstable](https://img.shields.io/debian/v/geeqie/sid?label=debian%20unstable)
![Flathub](https://img.shields.io/flathub/v/org.geeqie.Geeqie)
![Homebrew](https://img.shields.io/homebrew/v/geeqie)
![MacPorts](https://img.shields.io/macports/v/geeqie)
![Ubuntu](https://img.shields.io/ubuntu/v/geeqie)
![Snap](https://img.shields.io/snapcraft/v/geeqie/latest/edge)

### Translations

[![Languages](https://img.shields.io/badge/languages-38-blue)](https://github.com/BestImageViewer/geeqie/blob/master/po/LINGUAS)

## Contact

Please send any questions, problems or suggestions to the
[mailing list](mailto:geeqie@freelists.org) or open an issue on
[Geeqie at GitHub](https://github.com/BestImageViewer/geeqie/issues).

Unless you first subscribe to the mailing list, you will not receive automated
responses. Subscribe to the mailing list
[here](https://www.freelists.org/list/geeqie).

The project website is <https://www.geeqie.org/> and you will find the latest
sources in the [Geeqie repository](https://github.com/BestImageViewer/geeqie).

## Contributing

If you plan on making any major changes to the code that will be offered for
inclusion to the main source, please contact us first so that we can avoid
duplication of effort.

Known bugs are tracked in the
[Geeqie Bug Tracker](https://github.com/BestImageViewer/geeqie/issues).

## License

Geeqie is distributed under the [GNU General Public License](COPYING).
