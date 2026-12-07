#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Record the source commit, build type, and checksum of a CI AppImage.
##
## $1 AppImage filename in the current directory.
## $2 Meson build type used for the AppImage.

set -eu

[ "$#" -eq 2 ] || { printf 'Usage: %s filename buildtype\n' "$0" >&2; exit 1; }
commit=$(git rev-parse HEAD)
checksum=$(sha256sum "$1")
{
	printf 'Geeqie AppImage\nCommit: %s\nBuild type: %s\n' "$commit" "$2"
	printf '%s\n' "$checksum"
} > "$1.build-info.txt"
