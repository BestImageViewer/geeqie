#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Test ART ARP sidebar decoding without ART or a display.

import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
import xml.etree.ElementTree as ET

spec = importlib.util.spec_from_file_location('art_info', Path(__file__).resolve().parents[1] / 'tools/art-info.py')
info = importlib.util.module_from_spec(spec)
spec.loader.exec_module(info)


class ARTInfo(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.image = Path(self.directory.name) / "photo 'quoted' π.nef"
        self.sidecar = Path(str(self.image) + '.arp')

    def write(self, text):
        self.sidecar.write_text('[Version]\nAppVersion=1.26\nVersion=1045\n' + text)
        return info.read_report(self.image)

    def test_absent_and_unrelated_files_have_no_fields(self):
        self.assertTrue(all(value == '' for value in info.read_report(self.image).values()))
        self.sidecar.write_text('[General]\nRank=5\n')
        self.assertTrue(all(value == '' for value in info.read_report(self.image).values()))
        self.sidecar.write_text('[Version]\nAppVersion=other\nVersion=invalid\n')
        self.assertTrue(all(value == '' for value in info.read_report(self.image).values()))

    def test_profile_is_not_claimed_to_be_edited(self):
        report = self.write('')
        self.assertEqual(report['status'], 'Saved processing profile')
        self.assertEqual(report['version'], '1.26 (ARP 1045)')
        self.assertEqual(report['rating'], '')
        self.assertEqual(info.read_report(self.sidecar), report)

    def test_rating_and_trash_are_independent(self):
        for rank, expected in [('0', 'Unrated'), ('1', '1 star'), ('5', '5 stars'),
                               ('-1', 'Unknown'), ('6', 'Unknown')]:
            with self.subTest(rank=rank):
                report = self.write('[General]\nRank=' + rank + '\nInTrash=true\n')
                self.assertEqual(report['rating'], expected)
                self.assertEqual(report['trash'], 'Yes')

    def test_color_labels(self):
        for index, name in enumerate(('None', 'Red', 'Yellow', 'Green', 'Blue', 'Purple')):
            self.assertEqual(self.write('[General]\nColorLabel=' + str(index) + '\n')['label'], name)
        self.assertEqual(self.write('[General]\nColorLabel=6\n')['label'], 'Unknown')

    def test_keyword_list_escaping_and_no_interpolation(self):
        report = self.write('[IPTC]\nKeywords=Birds & wildlife;π;semi\\;colon;100%;Birds & wildlife;\n')
        self.assertEqual(report['tags'], 'Birds & wildlife; π; semi;colon; 100%')
        self.assertEqual(self.write('[IPTC]\nKeywords=;\n')['tags'], 'None')
        self.assertEqual(self.write('[IPTC]\nKeywords=bad\\q;\n')['tags'], 'Unknown (invalid keyword list)')
        self.assertEqual(info.profile_info.string_list('back\\\\slash;\\sleading;'), ['back\\slash', ' leading'])

    def test_processing_values_and_explicit_enabled_sections(self):
        report = self.write('[Exposure]\nCompensation=0.25\nAuto=true\n'
                            '[White Balance]\nSetting=Camera\nTemperature=6500\nEnabled=true\n'
                            '[Crop]\nEnabled=false\n[Resize]\nEnabled=true\n')
        self.assertEqual(report['exposure'], '+0.25 EV; auto: Yes')
        self.assertEqual(report['white-balance'], 'Camera; stored 6500 K')
        self.assertEqual(report['crop'], 'No')
        self.assertEqual(report['resize'], 'Yes')
        self.assertEqual(report['tools'], 'White Balance, Resize')

    def test_invalid_numbers_do_not_appear_as_measurements(self):
        for value in ('nan', 'inf', '-inf', 'nonsense'):
            report = self.write('[Exposure]\nCompensation=' + value + '\n'
                                '[White Balance]\nTemperature=' + value + '\n')
            self.assertEqual(report['exposure'], 'Unknown')
            self.assertEqual(report['white-balance'], '')

    def test_corrupt_and_duplicate_keys_are_reported(self):
        self.sidecar.write_text('broken text')
        self.assertEqual(info.read_report(self.image)['status'], 'Unknown (unreadable profile)')
        self.assertEqual(self.write('[General]\nRank=1\nRank=5\n')['status'], 'Unknown (unreadable profile)')

    def test_glib_default_group_does_not_inject_defaults(self):
        report = self.write('[DEFAULT]\nEnabled=true\nRank=5\n[General]\nInTrash=false\n')
        self.assertEqual(report['rating'], '')
        self.assertEqual(report['tools'], 'None explicitly enabled')

    def test_profile_modification_time_is_explicitly_a_file_timestamp(self):
        self.write('')
        os.utime(self.sidecar, (1, 1))
        self.assertEqual(info.read_report(self.image)['modified'], '1970-01-01 00:00:01 UTC')

    def test_sidebar_limit_and_line_protocol(self):
        self.assertEqual(info.profile_info.display_text('a\tb\nc'), 'a b c')
        value = info.profile_info.display_text('π' * 200)
        self.assertEqual(len(value), 150)
        self.assertTrue(value.endswith('…'))

    def test_sidebar_keys_and_empty_entry_visibility(self):
        path = Path(__file__).resolve().parents[1] / 'tools/art-sidebar.xml'
        pane = ET.parse(path).find('.//pane_exif')
        self.assertEqual(pane.get('show_all'), 'false')
        self.assertEqual({entry.get('key') for entry in pane.findall('entry')},
                         {'lua.art-' + field + '.lua' for field in info.FIELDS})
        self.assertTrue(all(entry.get('if_set') == 'true' and entry.get('editable') == 'false'
                            for entry in pane.findall('entry')))


    def test_snapshots_do_not_count_as_active_tools(self):
        report = self.write('[Exposure]\nEnabled=true\n[Snapshot_1 Resize]\nEnabled=true\n')
        self.assertEqual(report['tools'], 'Exposure')

    def test_pp3_is_not_used_for_art(self):
        Path(str(self.image) + '.pp3').write_text('[Version]\nAppVersion=5.13\nVersion=353\n')
        self.assertTrue(all(value == '' for value in info.read_report(self.image).values()))


if __name__ == '__main__':
    unittest.main()
