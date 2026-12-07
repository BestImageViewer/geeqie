#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Test AppImage release preparation without network access or uploads.

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SOURCE = Path(sys.argv.pop(1)).resolve()
COMMIT = 'a' * 40
IMAGE = b'ELF fixture header..............' + b'U' * 16 + b'filesystem payload' * 20
OFFSET = 32

TOOL = '''#!/usr/bin/env python3
import hashlib
import json
import os
from pathlib import Path
import sys

name = Path(sys.argv[0]).name
args = sys.argv[1:]
if name == 'git':
    if args[0] == '-C':
        args = args[2:]
    if args[0] == 'tag':
        print('v3.10\\nv3.9')
    elif args[-1].endswith('^{tree}'):
        print(('e' if args[-1].startswith('b' * 40) else 'd') * 40)
    else:
        print('a' * 40)
elif name == 'wget':
    output = Path(args[args.index('-O') + 1])
    fixture = Path(os.environ['FIXTURE']) / output.name
    if not fixture.exists():
        sys.exit(1)
    output.write_bytes(fixture.read_bytes())
elif name == 'readelf':
    if not os.environ.get('NO_SECTION'):
        print('[ 8] .upd_info PROGBITS 00000000 000020 000010 00 A 0 0 1')
elif name == 'gh':
    Path(os.environ['UPLOAD_LOG']).write_text(json.dumps(args))
'''


class AppImageReleaseTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='geeqie-appimages-test.')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.bin = self.root / 'bin'
        self.bin.mkdir()
        for name in ('git', 'wget', 'readelf', 'gh'):
            path = self.bin / name
            path.write_text(TOOL)
            path.chmod(0o755)
        self.fixture = self.root / 'fixture'
        self.fixture.mkdir()
        self.images = [f'Geeqie{minimal}-latest-{arch}.AppImage'
                       for minimal, arch in (('', 'x86_64'), ('-minimal', 'x86_64'),
                                             ('', 'aarch64'), ('-minimal', 'aarch64'),
                                             ('', 'x86_64-debug'))]
        for name in self.images:
            (self.fixture / name).write_bytes(IMAGE)
            build_type = 'debug' if '-debug.' in name else 'debugoptimized'
            (self.fixture / (name + '.build-info.txt')).write_text(
                f'Geeqie AppImage\nCommit: {COMMIT}\nBuild type: {build_type}\n'
                f'{hashlib.sha256(IMAGE).hexdigest()}  {name}\n')
        self.upload_log = self.root / 'uploaded.json'
        self.env = dict(os.environ, PATH=f'{self.bin}:{os.environ["PATH"]}',
                        TMPDIR=str(self.root), FIXTURE=str(self.fixture),
                        UPLOAD_LOG=str(self.upload_log))

    def run_script(self, *args):
        return subprocess.run(['sh', str(SOURCE / 'packaging/new-release-appimages.sh'),
                               *args], env=self.env, text=True, capture_output=True,
                              check=False)

    def output_dir(self):
        return next(self.root.glob('geeqie-appimages.*'))

    def test_prepare_all_variants_without_upload(self):
        result = self.run_script('-v', '3.5')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(self.upload_log.exists())
        output = self.output_dir()
        self.assertEqual(len(list(output.glob('*.AppImage'))), 5)
        self.assertEqual(len(list(output.iterdir())), 10)
        for image in output.glob('*.AppImage'):
            content = image.read_bytes()
            self.assertEqual(content, IMAGE[:OFFSET] + bytes(16) + IMAGE[OFFSET + 16:])
            self.assertTrue(os.access(image, os.X_OK))
            info = Path(str(image) + '.build-info.txt').read_text()
            self.assertIn(f'{hashlib.sha256(content).hexdigest()}  {image.name}', info)
            self.assertIn('Automatic updates: disabled', info)

    def test_explicit_upload_includes_debug_and_metadata(self):
        result = self.run_script('-v', '3.5', '-r')
        self.assertEqual(result.returncode, 0, result.stderr)
        args = json.loads(self.upload_log.read_text())
        self.assertEqual(args[:5], ['release', 'upload', 'v3.5', '--repo',
                                   'BestImageViewer/geeqie'])
        self.assertEqual(len(args[5:]), 10)
        self.assertTrue(any(name.endswith('x86_64-debug.AppImage') for name in args))

    def test_version_sorted_default(self):
        result = self.run_script()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('Preparing v3.10', result.stdout)

    def test_reject_mismatched_commit_before_upload(self):
        path = self.fixture / (self.images[-1] + '.build-info.txt')
        path.write_text(path.read_text().replace(COMMIT, 'b' * 40))
        result = self.run_script('-v', '3.5', '-r')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Source commit mismatch', result.stderr)
        self.assertFalse(self.upload_log.exists())

    def test_accept_identical_tree_with_different_commit(self):
        commit = 'c' * 40
        for path in self.fixture.glob('*.build-info.txt'):
            path.write_text(path.read_text().replace(COMMIT, commit))
        result = self.run_script('-v', '3.5')
        self.assertEqual(result.returncode, 0, result.stderr)
        for path in self.output_dir().glob('*.build-info.txt'):
            text = path.read_text()
            self.assertIn(f'Commit: {commit}\n', text)
            self.assertIn(f'Release commit: {COMMIT}\n', text)

    def test_reject_corrupt_download(self):
        (self.fixture / self.images[0]).write_bytes(b'corrupt')
        result = self.run_script('-v', '3.5', '-r')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Checksum mismatch', result.stderr)
        self.assertFalse(self.upload_log.exists())

    def test_reject_missing_metadata(self):
        (self.fixture / (self.images[0] + '.build-info.txt')).unlink()
        result = self.run_script('-v', '3.5', '-r')
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.upload_log.exists())

    def test_reject_missing_update_section(self):
        self.env['NO_SECTION'] = '1'
        result = self.run_script('-v', '3.5', '-r')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('No update information section', result.stderr)
        self.assertFalse(self.upload_log.exists())

    def test_build_info_helper(self):
        image = self.root / 'test.AppImage'
        image.write_bytes(IMAGE)
        result = subprocess.run(['sh', str(SOURCE / 'packaging/appimage-build-info.sh'),
                                 image.name, 'debug'], cwd=self.root, env=self.env,
                                text=True, capture_output=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        text = Path(str(image) + '.build-info.txt').read_text()
        self.assertIn(f'Commit: {COMMIT}\nBuild type: debug\n', text)
        self.assertIn(hashlib.sha256(IMAGE).hexdigest(), text)


if __name__ == '__main__':
    unittest.main()
