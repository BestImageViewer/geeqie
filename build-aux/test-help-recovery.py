#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check that replacing generated help preserves the previous manual on failure."""

from pathlib import Path
import runpy
import tempfile
import unittest
from unittest.mock import patch


replace_manual = runpy.run_path(str(Path(__file__).with_name('build-help.py')))['replace_manual']


class HelpRecovery(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='geeqie-help-recovery-')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.output = self.root / 'manual'
        self.generated = self.root / 'generated'
        for path, contents in [(self.output, 'previous'), (self.generated, 'new')]:
            path.mkdir()
            (path / 'GuideIndex.html').write_text(contents, encoding='utf-8')

    def test_success_replaces_previous_manual(self):
        replace_manual(self.generated, self.output)
        self.assertEqual((self.output / 'GuideIndex.html').read_text(), 'new')
        self.assertFalse(list(self.root.glob('.geeqie-help-previous-*')))

    def test_failed_replacement_restores_previous_manual(self):
        rename = Path.rename

        def fail_new(path, target):
            if path == self.generated:
                raise OSError('replacement failed')
            return rename(path, target)

        with patch.object(Path, 'rename', fail_new), self.assertRaises(OSError):
            replace_manual(self.generated, self.output)
        self.assertEqual((self.output / 'GuideIndex.html').read_text(), 'previous')
        self.assertFalse(list(self.root.glob('.geeqie-help-previous-*')))

    def test_failed_rollback_retains_backup(self):
        rename = Path.rename

        def fail_replacement_and_rollback(path, target):
            if Path(target) == self.output:
                raise OSError('destination unavailable')
            return rename(path, target)

        with patch.object(Path, 'rename', fail_replacement_and_rollback), self.assertRaisesRegex(RuntimeError, 'retained at'):
            replace_manual(self.generated, self.output)
        backups = list(self.root.glob('.geeqie-help-previous-*/manual/GuideIndex.html'))
        self.assertEqual(len(backups), 1)
        self.assertEqual(backups[0].read_text(), 'previous')


if __name__ == '__main__':
    unittest.main()
