#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Install both prebuilt manuals through Meson without documentation generators."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


source = Path(__file__).resolve().parents[1]
scripts = source / 'build-aux'
meson = shutil.which('meson')
with tempfile.TemporaryDirectory(prefix='geeqie-prebuilt-help-') as temporary:
    root = Path(temporary)
    fixture = root / 'archive'
    (fixture / 'build-aux').mkdir(parents=True)
    (fixture / 'doc').mkdir()
    for directory in ['docbook', 'graphics']:
        shutil.copytree(source / 'doc' / directory, fixture / 'doc' / directory)
    shutil.copy2(source / 'doc/meson.build', fixture / 'doc/meson.build')
    for name in ['build-help.py', 'install-html-help.sh', 'test-help-configuration.py']:
        shutil.copy2(scripts / name, fixture / 'build-aux' / name)
    (fixture / 'meson.build').write_text("""project('prebuilt-help-test')
fs = import('fs')
conf_data = configuration_data()
conf_data.set('HAVE_LUA', get_option('with_lua') ? 1 : 0)
htmldir = join_paths(get_option('prefix'), 'share/doc/geeqie/html')
subdir('doc')
""", encoding='utf-8')
    (fixture / 'meson_options.txt').write_text("""option('with_lua', type: 'boolean', value: true)
option('yelp_build', type: 'feature', value: 'enabled')
option('doxygen', type: 'feature', value: 'enabled')
option('help_pdf', type: 'feature', value: 'disabled')
""", encoding='utf-8')

    for variant, flags in [('html', []), ('html-no-lua', ['--no-lua'])]:
        manual = fixture / 'doc/prebuilt' / variant
        subprocess.run([sys.executable, scripts / 'build-help.py', manual, *flags], check=True)

    # Match the archive case that previously attempted to build a nonexistent
    # generation target. Meson recognizes exit 77 as an intentional skip.
    result = subprocess.run([sys.executable, fixture / 'build-aux/test-help-configuration.py'])
    if result.returncode != 77:
        raise AssertionError('Generation-only dependency test did not skip prebuilt help')

    binaries = root / 'bin'
    binaries.mkdir()
    for name in ['python3', 'ninja', 'sh']:
        (binaries / name).symlink_to(shutil.which(name))
    env = dict(os.environ, PATH=str(binaries))
    stage = root / 'installed'
    for lua, flags in [('true', []), ('false', ['--no-lua'])]:
        build = root / ('build-' + lua)
        subprocess.run([meson, 'setup', build, fixture, '--prefix=/usr', '-Dwith_lua=' + lua], env=env, check=True)
        subprocess.run([meson, 'install', '-C', build, '--destdir', stage, '--no-rebuild'], env=env, check=True)
        installed = stage / 'usr/share/doc/geeqie/html'
        subprocess.run([sys.executable, scripts / 'check-help.py', installed, *flags], check=True)
