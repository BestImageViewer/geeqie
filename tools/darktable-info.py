#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Read saved darktable sidebar information from an XMP sidecar.
## @details Used by darktable-status.lua. Uses only Python's standard library;
## never opens darktable or writes image, sidecar, or database files.

"""Read darktable XMP and emit tab-separated fields for the Lua sidebar script."""

import argparse
from datetime import datetime, timedelta, timezone
from pathlib import Path
import re
import xml.etree.ElementTree as ET

DT = '{http://darktable.sf.net/}'
RDF = '{http://www.w3.org/1999/02/22-rdf-syntax-ns#}'
XMP = '{http://ns.adobe.com/xap/1.0/}'
DC = '{http://purl.org/dc/elements/1.1/}'
LR = '{http://ns.adobe.com/lightroom/1.0/}'
FIELDS = ('rating', 'labels', 'tags', 'hierarchical-tags', 'modules', 'history-length',
          'version', 'imported', 'changed', 'exported', 'printed')


def scalar(root, key):
    """Read attribute or element forms, rejecting conflicting duplicate values."""
    values = []
    for element in root.iter():
        value = element.get(key)
        if element.tag == key:
            value = element.text or ''
        if value is not None:
            values.append(value.strip())
    if len(set(values)) > 1:
        return '?'
    return values[0] if values else None


def sequence(root, key):
    """Read RDF lists in document order without duplicate values."""
    return list(dict.fromkeys((item.text or '').strip()
                             for field in root.iter(key) for item in field.iter(RDF + 'li')
                             if (item.text or '').strip()))


def timestamp(value):
    """Handle legacy Unix seconds and darktable's microseconds since year 1."""
    if value is None or value in ('0', '-1', ''):
        return 'Not recorded'
    try:
        number = int(value)
        if number <= 0:
            return 'Unknown'
        if number > 253402300799:  # Largest Unix timestamp representable by datetime.
            date = datetime(1, 1, 1, tzinfo=timezone.utc) + timedelta(microseconds=number)
        else:
            date = datetime(1970, 1, 1, tzinfo=timezone.utc) + timedelta(seconds=number)
        return date.isoformat(sep=' ', timespec='seconds').replace('+00:00', ' UTC')
    except (ValueError, OverflowError):
        return 'Unknown'


def read_report(image):
    """Return display fields without inferring an edit from sidecar existence."""
    image = Path(image)
    sidecar = image if image.suffix.lower() == '.xmp' else Path(str(image) + '.xmp')
    report = dict.fromkeys(FIELDS, '')
    report['source'] = 'missing'
    report['darktable'] = 'no'
    try:
        root = ET.parse(sidecar).getroot()
    except FileNotFoundError:
        return report
    except (OSError, ET.ParseError, ValueError):
        report.update(dict.fromkeys(FIELDS, 'Unknown (unreadable sidecar)'))
        report['source'] = 'invalid'
        report['darktable'] = 'unknown'
        return report
    report['source'] = 'sidecar'
    if not any(element.tag.startswith(DT) or any(key.startswith(DT) for key in element.attrib)
               for element in root.iter()):
        return report
    report['darktable'] = 'yes'
    for name in ('basic', 'auto', 'current'):
        value = scalar(root, DT + 'history_' + name + '_hash')
        if value is not None:
            report[name] = value.lower() if re.fullmatch(r'[0-9a-fA-F]{32}', value) else '?'

    rating = scalar(root, XMP + 'Rating')
    if rating is None:
        report['rating'] = 'Not recorded'
    elif rating == '-1':
        report['rating'] = 'Rejected'
    elif rating == '0':
        report['rating'] = 'Unrated'
    elif rating in ('1', '2', '3', '4', '5'):
        report['rating'] = rating + (' star' if rating == '1' else ' stars')
    else:
        report['rating'] = 'Unknown'

    colors = ('Red', 'Yellow', 'Green', 'Blue', 'Purple')
    labels = sequence(root, DT + 'colorlabels')
    report['labels'] = ', '.join(colors[int(value)] if value in ('0', '1', '2', '3', '4')
                                  else 'Unknown (' + value + ')' for value in labels) or 'None'
    report['tags'] = '; '.join(sequence(root, DC + 'subject')) or 'None'
    report['hierarchical-tags'] = '; '.join(sequence(root, LR + 'hierarchicalSubject')) or 'None'
    report['version'] = scalar(root, DT + 'version_name') or 'Not recorded'
    history = root.find('.//' + DT + 'history')
    if history is not None:
        entries = list(history.iter(RDF + 'li'))
        operations = [scalar(item, DT + 'operation') for item in entries]
        report['modules'] = ', '.join(dict.fromkeys(op for op in operations if op and op != '?')) or 'None'
        report['history-length'] = str(len(entries)) + ' recorded steps'
    else:
        report['modules'] = 'Unknown (history unavailable)'
        report['history-length'] = 'Unknown (history unavailable)'
    for field, key in (('imported', 'import'), ('changed', 'change'),
                       ('exported', 'export'), ('printed', 'print')):
        report[field] = timestamp(scalar(root, DT + key + '_timestamp'))
    return report


def display_text(value):
    """Keep the line protocol intact and mark the sidebar's 150-character limit."""
    value = ' '.join(value.split())
    return value if len(value) <= 150 else value[:149] + '…'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path, help='image whose image.ext.xmp sidecar should be read')
    args = parser.parse_args()
    for key, value in read_report(args.image).items():
        print(key + '\t' + display_text(value))


if __name__ == '__main__':
    main()
