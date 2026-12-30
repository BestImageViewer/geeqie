#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check local assets and internal links in a generated HTML manual."""

import argparse
from html.parser import HTMLParser
import json
from pathlib import Path
import re
from urllib.parse import unquote, urlsplit


class Page(HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.ids = set()
        self.links = []
        self.feed(path.read_text(encoding='utf-8'))
        self.close()

    def handle_starttag(self, tag, attributes):
        for name, value in attributes:
            if not value:
                continue
            if name == 'id' or (tag == 'a' and name == 'name'):
                self.ids.add(value)
            if name in ('href', 'src'):
                self.links.append(value)


def check(root, lua):
    manifest = root / '.geeqie-help-files.json'
    owned = None
    if manifest.is_file():
        owned = set()
        for name in json.loads(manifest.read_text(encoding='utf-8')):
            relative = Path(name)
            if relative.is_absolute() or '..' in relative.parts:
                raise ValueError(f'Unsafe manual inventory path: {name}')
            owned.add(root / relative)
    # An installed manual can coexist with unrelated user files or unowned
    # assets left by a pre-inventory installation. Validate only managed pages.
    pages = {path: Page(path) for path in root.rglob('*.html') if owned is None or path in owned}
    required = ['index.html', 'GuideIndex.html', 'GuideReference.html']
    if lua:
        required.extend(['GuideReferenceLua.html', 'GuideReferenceLuaAPI.html'])
    for name in required:
        if root / name not in pages or not (root / name).stat().st_size:
            raise ValueError(f'Missing manual page: {name}')
    if lua:
        links = pages[root / 'GuideReferenceLuaAPI.html'].links
        if './lua-api/html/lua_8cc.html' in links:
            api = root / 'lua-api/html/lua_8cc.html'
            if not api.is_file() or not api.stat().st_size:
                raise ValueError('Missing local Lua API page')
        elif 'https://www.geeqie.org/help/lua-api/html/lua_8cc.html' not in links:
            raise ValueError('Expected a local or online Lua API link')
    if not lua:
        api = root / 'lua-api'
        if (owned is None and api.exists()) or (owned is not None and any(path == api or api in path.parents for path in owned)):
            raise ValueError('Unexpected managed Lua API files')
    for path, page in pages.items():
        if not lua and re.search(r'\blua\b|GuideReferenceLua', path.read_text(encoding='utf-8'), re.I):
            raise ValueError(f'Unexpected Lua content in {path}')
        for link in page.links:
            url = urlsplit(link)
            if url.scheme or url.netloc:
                continue
            dest = (path.parent / unquote(url.path)).resolve() if url.path else path
            if root not in dest.parents or not dest.is_file():
                raise ValueError(f'{path}: missing local target {link}')
            if url.fragment and dest in pages and unquote(url.fragment) not in pages[dest].ids:
                raise ValueError(f'{path}: missing anchor {link}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--no-lua', action='store_true')
    args = parser.parse_args()
    check(args.root.resolve(), not args.no_lua)
