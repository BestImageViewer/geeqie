#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Install generated HTML help, preserving relative symbolic links.
##
## $1 Generated HTML directory
## $2 Absolute configured HTML installation directory
## DESTDIR is supplied by Meson for staged installations.

set -eu

source_dir="$1"
destination="${DESTDIR:-}$2"

if [ ! -f "$source_dir/GuideIndex.html" ]; then
	printf '%s\n' "Generated HTML help is missing: $source_dir/GuideIndex.html" >&2
	exit 1
fi

mkdir -p "$destination"
cp -RP "$source_dir/." "$destination/"
