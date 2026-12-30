#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Stage the latest published stable manual in the sibling website.
## Requires gh, Git, Python 3, Yelp, Doxygen and the PDF build dependencies.
## Review and commit the website changes separately.

set -eu
cd "$(dirname "$0")/.."
website="$(cd ../geeqie.github.io && pwd)"
test -e "$website/.git" && test -d "$website/help" || {
	printf '%s\n' 'Expected the sibling geeqie.github.io checkout' >&2
	exit 1
}
check_clean()
{
	changes=$(git -C "$website" status --porcelain -- help help-pdf/help.pdf help-version.txt)
	if [ -n "$changes" ]; then
		printf 'Website manual has pending changes:\n%s\n' "$changes" >&2
		exit 1
	fi
}
check_clean

repo=repos/BestImageViewer/geeqie
tag=$(gh api "$repo/releases/latest" --jq .tag_name)
printf '%s\n' "$tag" | grep -Eq '^v[0-9]+\.[0-9]+(\.[0-9]+)?$' || exit 1
commit=$(gh api "$repo/commits/$tag" --jq .sha)
if [ "$(git rev-parse --verify "refs/tags/$tag^{commit}")" != "$commit" ]; then
	printf 'Fetch and verify the published tag %s before generating help.\n' "$tag" >&2
	exit 1
fi

# Export only the tagged files. Never reuse the developer's build directory.
tmp=$(mktemp -d "${TMPDIR:-/tmp}/geeqie-web-help.XXXXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/source"
git archive -o "$tmp/source.tar" "$commit"
tar -xf "$tmp/source.tar" -C "$tmp/source"
# Earlier releases used a relative HTML link even in downloaded PDFs.
sed -i 's|url="./lua-api/html/lua_8cc.html"|url="https://www.geeqie.org/help/lua-api/html/lua_8cc.html"|' \
	"$tmp/source/doc/docbook/GuideReferenceLuaAPI.xml"
python3 build-aux/build-help.py "$tmp/help" --source "$tmp/source"
meson setup "$tmp/build" "$tmp/source" --wrap-mode=nodownload \
	-Dgit=disabled -Dunit_tests=disabled -Dyelp_build=disabled -Dhelp_pdf=enabled -Dlua=enabled
ninja -C "$tmp/build" doc/help.pdf
pdfinfo "$tmp/build/doc/help.pdf" > /dev/null
python3 build-aux/check-help.py "$tmp/help"
check_clean
python3 - "$website" "$tmp" "$tag" <<'PY'
from pathlib import Path
import shutil
import sys
import tempfile

site, source, tag = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3]
# Stage on the destination filesystem so each rename is local.
with tempfile.TemporaryDirectory(dir=site) as directory:
    stage = Path(directory)
    shutil.copytree(source / 'help', stage / 'help')
    shutil.copyfile(source / 'build/doc/help.pdf', stage / 'help.pdf')
    (stage / 'help-version.txt').write_text(tag + '\n')
    installed = []
    try:
        for name in ['help', 'help-pdf/help.pdf', 'help-version.txt']:
            path = site / name
            path.parent.mkdir(exist_ok=True)
            backup = stage / ('old-' + path.name)
            if path.exists():
                path.rename(backup)
            installed.append((path, backup))
            (stage / path.name).rename(path)
    except BaseException:
        for path, backup in reversed(installed):
            if path.exists():
                path.rename(stage / path.name)
            if backup.exists():
                backup.rename(path)
        raise
PY
printf 'Prepared %s help. Review the website working tree before committing.\n' "$tag"
