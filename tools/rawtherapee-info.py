#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Read saved RawTherapee PP3 settings for Geeqie's optional sidebar.
## @details Uses Python's standard library. Reads only image.ext.pp3 beside the
## image, never RawTherapee's private cache, and never modifies any files.

"""Read a RawTherapee PP3 sidecar and emit tab-separated display fields."""

import argparse
import configparser
from datetime import datetime, timezone
import math
from pathlib import Path

FIELDS = ('status', 'rating', 'label', 'trash', 'tags', 'version', 'exposure',
          'white-balance', 'crop', 'resize', 'tools', 'modified')


def string_list(value):
    """Decode a GLib key-file string list, including escaped semicolons."""
    escapes = {'s': ' ', 'n': '\n', 't': '\t', 'r': '\r', '\\': '\\', ';': ';'}
    result, current = [], []
    index = 0
    while index < len(value):
        char = value[index]
        if char == '\\':
            index += 1
            if index >= len(value) or value[index] not in escapes:
                raise ValueError('Invalid key-file escape')
            current.append(escapes[value[index]])
        elif char == ';':
            if current:
                result.append(''.join(current))
            current = []
        else:
            current.append(char)
        index += 1
    if current:
        result.append(''.join(current))
    return list(dict.fromkeys(result))


def number(value):
    try:
        result = float(value)
        return result if math.isfinite(result) else None
    except (ValueError, TypeError):
        return None


def yes_no(value):
    return {'true': 'Yes', 'false': 'No'}.get(value.lower(), 'Unknown') if value else ''


def read_report(image, extension='.pp3', format_name='PP3'):
    """Read explicit saved values without inventing missing defaults or edits."""
    image = Path(image)
    sidecar = image if image.suffix.lower() == extension else Path(str(image) + extension)
    report = dict.fromkeys(FIELDS, '')
    profile = configparser.ConfigParser(interpolation=None, delimiters=('=',),
                                        empty_lines_in_values=False, default_section='')
    profile.optionxform = str
    try:
        with sidecar.open(encoding='utf-8-sig') as file:
            profile.read_file(file)
            saved_time = sidecar.stat().st_mtime
    except FileNotFoundError:
        return report
    except (OSError, UnicodeError, configparser.Error):
        report['status'] = 'Unknown (unreadable profile)'
        return report
    def get(section, key):
        return profile.get(section, key, fallback='')

    app_version = get('Version', 'AppVersion')
    pp_version = get('Version', 'Version')
    if not app_version or not pp_version.isdigit() or int(pp_version) <= 0:
        return report
    report['status'] = 'Saved processing profile'
    report['version'] = app_version + ' (' + format_name + ' ' + pp_version + ')'
    rank = get('General', 'Rank')
    if rank:
        report['rating'] = ('Unrated' if rank == '0' else
                            rank + (' star' if rank == '1' else ' stars')
                            if rank in ('1', '2', '3', '4', '5') else 'Unknown')
    colors = {'0': 'None', '1': 'Red', '2': 'Yellow', '3': 'Green', '4': 'Blue', '5': 'Purple'}
    label = get('General', 'ColorLabel')
    if label:
        report['label'] = colors.get(label, 'Unknown')
    report['trash'] = yes_no(get('General', 'InTrash'))
    keywords = get('IPTC', 'Keywords')
    if profile.has_option('IPTC', 'Keywords'):
        try:
            report['tags'] = '; '.join(string_list(keywords)) or 'None'
        except ValueError:
            report['tags'] = 'Unknown (invalid keyword list)'
    compensation = get('Exposure', 'Compensation')
    if compensation:
        value = number(compensation)
        report['exposure'] = f'{value:+g} EV' if value is not None else 'Unknown'
        automatic = get('Exposure', 'Auto')
        if automatic:
            report['exposure'] += '; auto: ' + yes_no(automatic)
    mode = get('White Balance', 'Setting')
    report['white-balance'] = mode
    temperature = number(get('White Balance', 'Temperature'))
    if temperature is not None and temperature > 0:
        report['white-balance'] += ('; ' if mode else '') + f'stored {temperature:g} K'
    report['crop'] = yes_no(get('Crop', 'Enabled'))
    report['resize'] = yes_no(get('Resize', 'Enabled'))
    metadata_sections = {'Version', 'General', 'IPTC', 'Exif', 'Metadata', 'DEFAULT'}
    enabled = [section for section in profile.sections()
               if section not in metadata_sections and not section.startswith('Snapshot_')
               and get(section, 'Enabled').lower() == 'true']
    report['tools'] = ', '.join(enabled) or 'None explicitly enabled'
    try:
        report['modified'] = datetime.fromtimestamp(saved_time, timezone.utc).strftime('%Y-%m-%d %H:%M:%S UTC')
    except (ValueError, OverflowError, OSError):
        report['modified'] = 'Unknown'
    return report


def display_text(value):
    value = ' '.join(value.split())
    return value if len(value) <= 150 else value[:149] + '…'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path, help='image whose image.ext.pp3 sidecar should be read')
    args = parser.parse_args()
    for key, value in read_report(args.image).items():
        print(key + '\t' + display_text(value))


if __name__ == '__main__':
    main()
