#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check Windows installer manual selection without a Windows build host."""

from pathlib import Path
import runpy
import tempfile
import unittest


packager = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'packaging/windows-portable.py'))


class WindowsHelp(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='geeqie windows help ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.build = self.root / 'build'
        self.source = self.root / 'source'
        self.build.mkdir()

    def configure(self, lua):
        (self.build / 'config.h').write_text(f'#define HAVE_LUA {int(lua)}\n', encoding='utf-8')

    def manual(self, directory, lua=False):
        directory.mkdir(parents=True, exist_ok=True)
        (directory / 'GuideIndex.html').write_text('<html></html>', encoding='utf-8')
        if lua:
            for name in ['GuideReferenceLua.html', 'GuideReferenceLuaAPI.html']:
                (directory / name).write_text('<html></html>', encoding='utf-8')
        return directory

    def test_generated_variant(self):
        for lua, variant in [(True, 'html'), (False, 'html-no-lua')]:
            with self.subTest(lua=lua):
                self.configure(lua)
                expected = self.manual(self.build / 'doc' / variant)
                self.assertEqual(packager['find_html_help'](self.build, self.source), expected)

    def test_prebuilt_variant_takes_precedence(self):
        for lua, variant in [(True, 'html'), (False, 'html-no-lua')]:
            with self.subTest(lua=lua):
                self.configure(lua)
                self.manual(self.build / 'doc' / variant)
                expected = self.manual(self.source / 'doc/prebuilt' / variant)
                self.assertEqual(packager['find_html_help'](self.build, self.source), expected)

    def test_wrong_variant_is_rejected(self):
        self.configure(False)
        self.manual(self.build / 'doc/html')
        self.manual(self.source / 'doc/prebuilt/html')
        with self.assertRaisesRegex(ValueError, '--html-help'):
            packager['find_html_help'](self.build, self.source)

    def test_empty_manual_is_rejected(self):
        self.configure(False)
        manual = self.manual(self.build / 'doc/html-no-lua')
        (manual / 'GuideIndex.html').write_text('', encoding='utf-8')
        with self.assertRaises(ValueError):
            packager['find_html_help'](self.build, self.source)

    def test_explicit_directory_is_staged(self):
        manual = self.manual(self.root / 'external manual')
        files = {}
        packager['add_html_help'](files, manual, False)
        destination = Path('share/doc/geeqie/html')
        self.assertEqual(files[destination / 'GuideIndex.html'], manual / 'GuideIndex.html')
        self.assertEqual(files[destination / 'index.html'], manual / 'GuideIndex.html')

    def test_explicit_wrong_variants_are_rejected(self):
        for lua in [False, True]:
            with self.subTest(lua=lua):
                self.configure(lua)
                manual = self.manual(self.root / str(lua), lua=not lua)
                files = {}
                with self.assertRaisesRegex(ValueError, 'Lua'):
                    packager['add_html_help'](files, manual, packager['build_has_lua'](self.build))
                self.assertEqual(files, {})

    def test_explicit_lua_manual_is_staged(self):
        files = {}
        manual = self.manual(self.root / 'Lua manual', lua=True)
        packager['add_html_help'](files, manual, True)
        self.assertIn(Path('share/doc/geeqie/html/GuideReferenceLua.html'), files)


if __name__ == '__main__':
    unittest.main()
