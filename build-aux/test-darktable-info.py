#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Test darktable sidebar metadata decoding without darktable or a display.

import importlib.util
from pathlib import Path
import tempfile
import unittest
import xml.etree.ElementTree as ET

spec = importlib.util.spec_from_file_location('darktable_info', Path(__file__).resolve().parents[1] / 'tools/darktable-info.py')
info = importlib.util.module_from_spec(spec)
spec.loader.exec_module(info)


class DarktableInfo(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.image = Path(self.directory.name) / "photo 'quoted' π.jpg"
        self.sidecar = Path(str(self.image) + '.xmp')

    def write(self, contents, darktable=True):
        self.sidecar.write_text('<x:xmpmeta xmlns:x="adobe:ns:meta/" '
                                'xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" '
                                'xmlns:dt="http://darktable.sf.net/" '
                                'xmlns:xmp="http://ns.adobe.com/xap/1.0/" '
                                'xmlns:dc="http://purl.org/dc/elements/1.1/" '
                                'xmlns:lr="http://ns.adobe.com/lightroom/1.0/">'
                                '<rdf:RDF>' + ('<rdf:Description dt:xmp_version="5"/>' if darktable else '') + contents + '</rdf:RDF></x:xmpmeta>')
        return info.read_report(self.image)

    def test_ratings_and_rejection(self):
        for value, expected in [('0', 'Unrated'), ('1', '1 star'), ('5', '5 stars'),
                                ('-1', 'Rejected'), ('6', 'Unknown')]:
            with self.subTest(value=value):
                report = self.write('<rdf:Description xmp:Rating="' + value + '"/>')
                self.assertEqual(report['rating'], expected)
        self.assertEqual(self.write('<rdf:Description/>')['rating'], 'Not recorded')

    def test_labels_and_both_tag_types(self):
        report = self.write('''<rdf:Description>
          <dt:colorlabels><rdf:Seq><rdf:li>0</rdf:li><rdf:li>4</rdf:li><rdf:li>0</rdf:li></rdf:Seq></dt:colorlabels>
          <dc:subject><rdf:Bag><rdf:li>Birds &amp; wildlife</rdf:li><rdf:li>π</rdf:li></rdf:Bag></dc:subject>
          <lr:hierarchicalSubject><rdf:Bag><rdf:li>Animals|Birds</rdf:li></rdf:Bag></lr:hierarchicalSubject>
        </rdf:Description>''')
        self.assertEqual(report['labels'], 'Red, Purple')
        self.assertEqual(report['tags'], 'Birds & wildlife; π')
        self.assertEqual(report['hierarchical-tags'], 'Animals|Birds')

    def test_history_includes_disabled_and_repeated_steps(self):
        report = self.write('''<rdf:Description dt:version_name="Print version">
          <dt:history><rdf:Seq>
            <rdf:li dt:operation="exposure" dt:enabled="1"/>
            <rdf:li dt:operation="exposure" dt:enabled="1"/>
            <rdf:li dt:operation="crop" dt:enabled="0"/>
          </rdf:Seq></dt:history></rdf:Description>''')
        self.assertEqual(report['modules'], 'exposure, crop')
        self.assertEqual(report['history-length'], '3 recorded steps')
        self.assertEqual(report['version'], 'Print version')

    def test_hash_forms_and_conflicts(self):
        a, b = 'A' * 32, 'b' * 32
        report = self.write('<rdf:Description dt:history_basic_hash="' + a + '">'
                            '<dt:history_current_hash>' + b + '</dt:history_current_hash></rdf:Description>')
        self.assertEqual(report['basic'], a.lower())
        self.assertEqual(report['current'], b)
        report = self.write('<rdf:Description dt:history_current_hash="' + a + '"/>'
                            '<rdf:Description dt:history_current_hash="' + b + '"/>')
        self.assertEqual(report['current'], '?')
        self.assertEqual(self.write('<rdf:Description dt:history_current_hash="gz01encoded"/>')['current'], '?')

    def test_legacy_and_current_timestamps(self):
        self.assertEqual(info.timestamp('1'), '1970-01-01 00:00:01 UTC')
        self.assertEqual(info.timestamp('62135596801000000'), '1970-01-01 00:00:01 UTC')
        for value in (None, '', '0', '-1'):
            self.assertEqual(info.timestamp(value), 'Not recorded')
        for value in ('invalid', '-2', '9' * 40):
            self.assertEqual(info.timestamp(value), 'Unknown')

    def test_absent_and_invalid_sidecars(self):
        self.assertEqual(info.read_report(self.image)['source'], 'missing')
        self.sidecar.write_text('<broken>')
        self.assertEqual(info.read_report(self.image)['source'], 'invalid')
        report = self.write('<rdf:Description/>')
        self.assertEqual(report['source'], 'sidecar')
        self.assertEqual(report['tags'], 'None')
        self.assertNotIn('current', report)

    def test_non_darktable_metadata_is_suppressed(self):
        report = self.write('<rdf:Description xmp:Rating="5"><dc:subject><rdf:Bag>'
                            '<rdf:li>ordinary tag</rdf:li></rdf:Bag></dc:subject></rdf:Description>',
                            darktable=False)
        self.assertEqual(report['darktable'], 'no')
        self.assertTrue(all(report[field] == '' for field in info.FIELDS))
        self.assertEqual(info.read_report(Path(self.directory.name) / 'absent.jpg')['darktable'], 'no')

    def test_sidebar_limit_and_line_protocol(self):
        self.assertEqual(info.display_text('a\tb\nc'), 'a b c')
        text = info.display_text('π' * 200)
        self.assertEqual(len(text), 150)
        self.assertTrue(text.endswith('…'))

    def test_sidebar_hides_empty_darktable_entries(self):
        path = Path(__file__).resolve().parents[1] / 'tools/darktable-sidebar.xml'
        pane = ET.parse(path).find('.//pane_exif')
        self.assertEqual(pane.get('show_all'), 'false')
        entries = pane.findall('entry')
        self.assertEqual({entry.get('key') for entry in entries},
                         {'lua.darktable-' + field + '.lua' for field in ('status',) + info.FIELDS})
        self.assertTrue(all(entry.get('if_set') == 'true' and entry.get('editable') == 'false'
                            for entry in entries))


if __name__ == '__main__':
    unittest.main()
