#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Generate HTML for the application Lua API only.

set -eu
export SRCDIR="$1" DOCDIR="$2" PROJECT=Geeqie
cd "$SRCDIR"
VERSION=$(./build-aux/version.sh)
export VERSION
mkdir -p "$DOCDIR"
# Read the common settings first. Restrict input to the application file so
# tests/lua.cc cannot change the public filename to src_2lua_8cc.html.
doxygen - <<'CONFIG'
@INCLUDE = doc/doxygen.conf
INPUT = "$(SRCDIR)/src/lua.cc"
OUTPUT_DIRECTORY = "$(DOCDIR)"
EXCLUDE_SYMBOLS = L lua_callvalue lua_check_exif lua_check_image lua_init _XOPEN_SOURCE LUA_register_global LUA_register_meta
SHOW_INCLUDE_FILES = NO
SOURCE_BROWSER = NO
INLINE_SOURCES = NO
STRIP_CODE_COMMENTS = YES
IMAGE_PATH =
HTML_EXTRA_STYLESHEET =
HAVE_DOT = NO
PLANTUML_JAR_PATH =
QUIET = YES
GENERATE_HTML = YES
GENERATE_LATEX = NO
GENERATE_TAGFILE =
WARN_LOGFILE =
CONFIG
test -s "$DOCDIR/html/lua_8cc.html"
