#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate and stage both HTML manuals without using the current build output."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

scripts = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='geeqie help ') as tmp:
    manuals = {}
    for name, flags in [('minimal', ['--no-lua']), ('full', [])]:
        output = Path(tmp) / name
        result = subprocess.run([sys.executable, scripts / 'build-help.py', output, *flags],
                                env=dict(os.environ, PLANTUML_JAR_PATH=str(Path(tmp) / 'missing.jar')),
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode or 'error: PLANTUML_JAR_PATH' in result.stdout:
            raise AssertionError(result.stdout)
        manuals[name] = (output, flags)
    # The same destination must support upgrades in both directions while
    # preserving files that do not belong to the generated manual.
    stage = Path(tmp) / 'install'
    installed = stage / 'share/doc/geeqie/html'
    installed.mkdir(parents=True)
    notes = installed / 'local-notes.txt'
    notes.write_text('User documentation', encoding='utf-8')
    obsolete = manuals['full'][0] / 'obsolete-owned.css'
    obsolete.write_text('/* previous asset */', encoding='utf-8')
    for name in ['full', 'minimal', 'full']:
        output, flags = manuals[name]
        subprocess.run(['sh', scripts / 'install-html-help.sh', output, '/share/doc/geeqie/html'],
                       env=dict(os.environ, DESTDIR=str(stage)), check=True)
        subprocess.run([sys.executable, scripts / 'check-help.py',
                        installed, *flags], check=True)
        assert notes.read_text(encoding='utf-8') == 'User documentation'
        saved_api_notes = installed / 'lua-api/user-notes.txt'
        if name == 'full' and not saved_api_notes.exists():
            saved_api_notes.write_text('Keep these API notes', encoding='utf-8')
        assert saved_api_notes.read_text(encoding='utf-8') == 'Keep these API notes'
        if name == 'minimal':
            assert not (installed / obsolete.name).exists()

    # Migrate an installation created before the ownership inventory existed.
    legacy_stage = Path(tmp) / 'legacy-install'
    legacy = legacy_stage / 'share/doc/geeqie/html'
    shutil.copytree(manuals['full'][0], legacy, symlinks=True)
    (legacy / 'local-notes.txt').write_text('Keep me', encoding='utf-8')
    (legacy / 'GuideLocalNotes.html').write_text('<html>Local notes</html>', encoding='utf-8')
    api_notes = legacy / 'lua-api/notes.txt'
    api_notes.write_text('User notes about Lua', encoding='utf-8')
    api_page = legacy / 'lua-api/html/local-notes.html'
    api_page.write_text('<html>User notes about Lua</html>', encoding='utf-8')
    subprocess.run(['sh', scripts / 'install-html-help.sh', manuals['minimal'][0], '/share/doc/geeqie/html'],
                   env=dict(os.environ, DESTDIR=str(legacy_stage)), check=True)
    subprocess.run([sys.executable, scripts / 'check-help.py', legacy, '--no-lua'], check=True)
    assert (legacy / 'local-notes.txt').read_text(encoding='utf-8') == 'Keep me'
    assert (legacy / 'GuideLocalNotes.html').is_file()
    assert api_notes.read_text(encoding='utf-8') == 'User notes about Lua'
    assert api_page.read_text(encoding='utf-8') == '<html>User notes about Lua</html>'
    assert not (legacy / 'lua-api/html/lua_8cc.html').exists()
