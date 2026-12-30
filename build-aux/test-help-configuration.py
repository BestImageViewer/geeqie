#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise Meson's Doxygen feature states with the executable unavailable."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


source = Path(__file__).resolve().parents[1]
if (source / 'doc/prebuilt/html/index.html').is_file():
    print('Prebuilt Lua manual selected; dependency generation checks do not apply')
    sys.exit(77)
meson, ninja = shutil.which('meson'), shutil.which('ninja')
with tempfile.TemporaryDirectory(prefix='geeqie-help-configuration-') as temporary:
    root = Path(temporary)
    binaries = root / 'bin'
    binaries.mkdir()
    # Preserve the actual build tools while hiding every PATH copy of Doxygen.
    for directory in os.get_exec_path():
        path = Path(directory)
        if not path.is_dir():
            continue
        for program in path.iterdir():
            target = binaries / program.name
            if program.name != 'doxygen' and program.is_file() and not target.exists():
                target.symlink_to(program.resolve())
    env = dict(os.environ, PATH=str(binaries))
    env.update(CC=shutil.which('cc'), CXX=shutil.which('c++'))
    features = re.findall(r"option\('([^']+)'.*?type\s*:\s*'feature'", (source / 'meson_options.txt').read_text())
    options = {name: 'disabled' for name in features}
    options.update(lua='enabled', yelp_build='enabled')
    for state in ['auto', 'disabled', 'enabled']:
        build = root / state
        options['doxygen'] = state
        command = [meson, 'setup', str(build), str(source), '--wrap-mode=nodownload']
        command.extend(f'-D{name}={value}' for name, value in options.items())
        result = subprocess.run(command, env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if state == 'enabled':
            if result.returncode == 0 or "Program 'doxygen' not found" not in result.stdout:
                raise AssertionError(result.stdout)
        elif result.returncode:
            raise AssertionError(result.stdout)
        if state == 'auto':
            subprocess.run([ninja, '-C', build, 'doc/help-html.stamp'], env=env, check=True)
            page = build / 'doc/html/GuideReferenceLuaAPI.html'
            if 'https://www.geeqie.org/help/lua-api/html/lua_8cc.html' not in page.read_text():
                raise AssertionError('Missing online Lua API fallback')
            if (build / 'doc/html/lua-api').exists():
                raise AssertionError('Unexpected local API without Doxygen')
            subprocess.run([sys.executable, source / 'build-aux/check-help.py', build / 'doc/html'], check=True)
