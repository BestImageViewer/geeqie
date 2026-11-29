# Geeqie

GitHub Code Status:

![Build Status](https://github.com/BestImageViewer/geeqie/actions/workflows/check-build-actions.yml/badge.svg)
![GitHub Downloads](https://img.shields.io/github/downloads/BestImageViewer/geeqie/total)

Package Status:

[![Packaging status](https://repology.org/badge/tiny-repos/geeqie.svg)](https://repology.org/project/geeqie/versions)
[![latest packaged version(s)](https://repology.org/badge/latest-versions/geeqie.svg)](https://repology.org/project/geeqie/versions)

Versions:

![AppImage](https://img.shields.io/badge/AppImage-CI-blue)
![Arch](https://img.shields.io/archlinux/v/extra/x86_64/geeqie)
![Debian Stable](https://img.shields.io/debian/v/geeqie/trixie?label=debian%20stable)
![Debian Unstable](https://img.shields.io/debian/v/geeqie/sid?label=debian%20unstable)
![Flathub](https://img.shields.io/flathub/v/org.geeqie.Geeqie)
![Homebrew](https://img.shields.io/homebrew/v/geeqie)
![MacPorts](https://img.shields.io/macports/v/geeqie)
![Ubuntu](https://img.shields.io/ubuntu/v/geeqie)
![Snap](https://img.shields.io/snapcraft/v/geeqie/latest/edge)

Language Translations:

[![Languages](https://img.shields.io/badge/languages-38-blue)](po/LINGUAS)
[![Japanese translation](https://img.shields.io/badge/Japanese-100%25-brightgreen)](po/ja.po)
[![Swedish translation](https://img.shields.io/badge/Swedish-100%25-brightgreen)](po/sv.po)
[![German translation](https://img.shields.io/badge/German-81%25-brightgreen)](po/de.po)
[![Spanish translation](https://img.shields.io/badge/Spanish-80%25-brightgreen)](po/es.po)
[![Slovakian translation](https://img.shields.io/badge/Slovakian-74%25-brightgreen)](po/sk.po)
[![Catalan translation](https://img.shields.io/badge/Catalan-73%25-brightgreen)](po/ca.po)

## Geeqie - an image viewer

Geeqie is a free open software image viewer and organiser program for Linux,
FreeBSD and other Unix-like operating systems. It can be used as a simple
database-free image viewer, but it also has extensive capabilities.

Geeqie is a successor of GQview.

## Geeqie Features

Geeqie is a graphics file viewer. Basic features:

* Single click image viewing / navigation.

* Auto next folder - automatically advance to the next or previous sibling folder when reaching the last or first image in the current folder.

* Zoom functions.

* Thumbnails, with optional caching.

* Multiple file selection for move, copy, delete, rename, drag and drop.

* Thumbnail preview of the destination for move, copy and rename functions.

* On-the-fly renaming for move and copy functions, with formatted and auto-rename features.

* File grouping (an image having jpeg, RAW and xmp files will appear as a single entity).

* Selectable exif auto-rotation of images.

* Single click file copy or move to pre-defined folders - with undo feature.
* Drag and drop.

* Collections.

* Support for stereoscopic images
    * input: side-by-side (JPS) and MPO format
    * output: single image, anaglyph, SBS, mirror, SBS half size (3DTV)

* Viewing raster and vector images, in the following formats:
    * 3FR ANI ARW AVIF BMP CR2 CR3 CRW CUR DDS DJVU DNG ERF EXR FIT FITS FTS GIF GQV HEIC HEIF ICO JP2 JPE JPEG JPG JPS JXL KDC MEF MOS MPO MRW NEF NPY NRW ORF PBM PDF PEF PGM PNG PNM PPM PSD QIF QTIF RAF RAW RW2 SCR SR2 SRF SVG SVGZ TGA TIF TIFF WEBP XBM XPM.
    * Display images in archive files (.ZIP, .RAR etc.).
    * Animated GIF and WEBP files are supported.

* Preview and thumbnails of video clips can be displayed. Clips can be run via a defined external program.

* Images can be displayed singly in normal or fullscreen mode; static or slideshow mode; in sets of two or four per page for comparison; or as thumbnails of various sizes. Synchronised zoom when multi images are displayed.

* Pan(orama) view displays image thumbnails in calendar, grid, folder and other layouts.
* All available metadata and Exif/IPTC/XMP data can be displayed, as well as colour histograms and assigned tags, keywords and descriptions.

* Selectable image overlay display box - can contain any text or meta-data.

* Panels can be docked or floating.

* Tags, both predefined and custom, can be assigned to images, and stored either as image metadata (where the file format allows), sidecar files, or in directory metadata files. Keywords and descriptions can also be assigned.

* Reusable metadata templates apply descriptions, headlines, keywords, copyright, and custom fields to selected images, with options to replace, append, or clear values.

* Basic editing in the form of lossless 90/180-degree rotation and flipping is supported; external programs such as GIMP, Inkscape, and custom scripts using ImageMagick can be linked to allow further processing.

* Advanced searching is available using criteria such as filename, file size, age, image dimensions, similarity to a specified image, or by keywords or descriptions. If images have GPS coordinates embedded, you may also search for images within a radius of a geographical point.

* Geeqie supports applying the colour profile embedded in an image along with the system monitor profile (or a user-specified monitor profile).

* Geeqie sessions can be remotely controlled from external software, so it can be used as an image-viewer component of a bigger application.

* Geeqie includes a 'find duplicates' tool which can compare images using a variety of criteria (filename, file size, visual similarity, dimensions, image content), either within a single folder or between two folders. Finding duplicates ignoring the rotation of images is also supported.
* Images may be given a rating value (also known as a "star rating").

* Maps from [OpenStreetMap](https://www.openstreetmap.org) may be displayed in a side panel. If an image has GPS coordinates embedded, its position will be displayed on the map - if Image Direction is encoded, that will be displayed also. If an image does not have embedded GPS coordinates, it may be dragged-and-dropped onto the map to encode its position.

* Speed of operation can be increased by caching thumbnails and similarity data of images. When Geeqie is run as a stand-alone command line program (`GQ_CACHE_MAINTENANCE=y geeqie --cache-maintenance=&lt;path&gt;`) these data will be recursively created from the defined start point. This program can be called from `cron` or `anacron` so that cache updating is automatically done at specified intervals.

* Extensible via plugins.

## Documentation

* [Downloading, installing, and building](INSTALL.md)
* [Testing](TESTING.md)
* [Coding style](CODING.md)
* [Developer notes](DEVELOPER-NOTES.md)
* [Translators](TRANSLATORS.md)
* [Code of conduct](CODE_OF_CONDUCT.md)

## Bash completion

Native and Snap packages provide a Bash completion script. Flatpak and AppImage
users can export the same script with `--bash-completion=COMMAND` and install it
for a named host launcher. See the [setup instructions](doc/docbook/GuideReferenceCommandLine.xml).
The host needs the `bash-completion` package. Regenerate exported scripts after
upgrading Geeqie.

## Contact

Please send any questions, problems or suggestions to the
[mailing list](mailto:geeqie@freelists.org) or open an issue on
[Geeqie at GitHub](https://github.com/BestImageViewer/geeqie/issues).

Unless you first subscribe to the mailing list, you will not receive automated
responses. Subscribe to the mailing list
[here](https://www.freelists.org/list/geeqie).

The project website is <https://www.geeqie.org/> and you will find the latest
sources in the [Geeqie repository](http://geeqie.org/cgi-bin/gitweb.cgi?p=geeqie.git).

## Latest release

See the NEWS file in the installation folder, or
[Geeqie News at GitHub](https://github.com/BestImageViewer/geeqie/blob/master/NEWS).

See either the ChangeLog file or
[Geeqie ChangeLog](http://geeqie.org/cgi-bin/gitweb.cgi?p=geeqie.git;a=shortlog).

## Contributing

If you plan on making any major changes to the code that will be offered for
inclusion to the main source, please contact us first so that we can avoid
duplication of effort.

Known bugs are tracked in the
[Geeqie Bug Tracker](https://github.com/BestImageViewer/geeqie/issues).
