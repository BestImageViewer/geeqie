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

python3 - "$source_dir" "$destination" <<'PY'
import json
from pathlib import Path
import shutil
import sys
import tempfile

source, destination = (Path(value) for value in sys.argv[1:])
destination.mkdir(parents=True, exist_ok=True)
manifest = destination / '.geeqie-help-files.json'

def files_under(directory):
    return {path.relative_to(directory).as_posix() for path in directory.rglob('*')
            if path.is_file() or path.is_symlink()}

if manifest.is_file():
    previous = set(json.loads(manifest.read_text(encoding='utf-8')))
elif (destination / 'GuideIndex.html').is_file():
    # Without an inventory, supporting API assets cannot safely be distinguished
    # from user files. Remove only the reserved documentation entry pages.
    previous = {'index.html', 'GuideReferenceLua.html', 'GuideReferenceLuaAPI.html'}
    api = destination / 'lua-api'
    if not api.is_symlink():
        previous.update('lua-api/html/' + name for name in ['lua_8cc.html', 'index.html', 'files.html'])
else:
    previous = set()

current = files_under(source) - {manifest.name}
for name in previous | current:
    relative = Path(name)
    if relative.is_absolute() or '..' in relative.parts:
        raise ValueError(f'Unsafe manual inventory path: {name}')
    if not (destination / relative).parent.resolve().is_relative_to(destination.resolve()):
        raise ValueError(f'Manual inventory traverses a symbolic link: {name}')

# Copy before removing obsolete files. A failed copy retains the old inventory
# and does not discard pages from the previous installation.
for name in sorted(current):
    src, dest = source / name, destination / name
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.is_symlink() or (src.is_symlink() and dest.exists()):
        dest.unlink()
    shutil.copy2(src, dest, follow_symlinks=False)
for name in sorted(previous - current, key=lambda name: len(Path(name).parts), reverse=True):
    path = destination / name
    if path.is_file() or path.is_symlink():
        path.unlink()
    parent = path.parent
    while parent != destination:
        try:
            parent.rmdir()
        except OSError:
            break
        parent = parent.parent

with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', dir=destination, delete=False) as stream:
    temporary = Path(stream.name)
    json.dump(sorted(current), stream)
try:
    temporary.replace(manifest)
finally:
    temporary.unlink(missing_ok=True)
PY
